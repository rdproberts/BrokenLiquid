#include "board/Filling.h"

#include "board/Check.h"
#include "board/LayoutScene.h"
#include "electrical/Json.h"
#include "planar/Fill.h"
#include "planar/Pieces.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <future>
#include <limits>
#include <map>
#include <thread>

namespace bl::board {

using planar::Area;
using planar::Bounds;

namespace {

constexpr std::uint64_t kMethod = 1; // another one whenever the same board would be filled differently

// Two different ways to mix the same numbers: no two boards somebody makes come out the same in both.
struct Key {
    std::uint64_t one = 0x243F6A8885A308D3, two = 0x13198A2E03707344;

    void add(std::uint64_t v) {
        one = (one ^ v) * 0x9E3779B97F4A7C15;
        one ^= one >> 32;
        two = (two + v) * 0xC2B2AE3D27D4EB4F;
        two ^= two >> 29;
    }
    void add(Length v) { add(static_cast<std::uint64_t>(v)); }
    void add(int v) { add(static_cast<std::uint64_t>(static_cast<std::int64_t>(v))); }
    void add(double v) { add(std::bit_cast<std::uint64_t>(v + 0.0)); }
    void add(Point p) { add(p.x), add(p.y); }
    void add(const QUuid& id) {
        const QByteArray bytes = id.toRfc4122();
        for (qsizetype i = 0; i < bytes.size(); i += 4) {
            std::uint64_t v = 0;
            for (qsizetype k = i; k < i + 4; ++k) v = v << 8 | static_cast<unsigned char>(bytes[k]);
            add(v);
        }
    }
    void add(const Area& area) {
        for (const planar::Ring& ring : area.rings()) {
            add(static_cast<std::uint64_t>(ring.size()));
            for (const Point p : ring) add(p);
        }
    }
    void add(const planar::Shape& shape) {
        add(static_cast<std::uint64_t>(shape.index()));
        if (const auto* line = std::get_if<planar::Line>(&shape)) {
            add(line->start), add(line->end), add(line->halfWidth);
        } else if (const auto* arc = std::get_if<planar::Arc>(&shape)) {
            add(arc->centre), add(arc->start), add(arc->end), add(arc->halfWidth), add(arc->clockwise ? 1 : 0);
        } else if (const auto* circle = std::get_if<planar::Circle>(&shape)) {
            add(circle->centre), add(circle->radius);
        } else {
            add(std::get<Area>(shape));
        }
    }
    QByteArray text() const {
        const auto hex = [](auto n) { return QByteArray::number(static_cast<qulonglong>(n), 16).rightJustified(16, '0'); };
        return hex(one) + hex(two);
    }
    auto operator<=>(const Key&) const = default;
};

bool meet(const Bounds& a, const Bounds& b) {
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y;
}
Bounds grown(Bounds b, Length by) { return {b.low - Point{by, by}, b.high + Point{by, by}}; }

bool isStopped(Filler::Stop stop) { return stop && stop->load(std::memory_order_relaxed); }

// Runs f(0) to f(count - 1), several at a time.
template <class F> void inThreads(std::size_t count, unsigned threads, F&& f) {
    std::atomic_size_t next{0};
    const auto work = [&] {
        for (std::size_t i = next++; i < count; i = next++) f(i);
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < std::min<std::size_t>(threads, count); ++i) jobs.push_back(std::async(std::launch::async, work));
    work();
    for (auto& job : jobs) job.get();
}

} // namespace

bool fits(const Filling& filling, const CopperArea& area) { return filling.net == area.net && filling.layer == area.layer; }

Area boardOf(const Design& design) { return design.form.shape ? design.form.shape->board : Area(); }

Area boundaryOf(const CopperArea& area, const Area& board) {
    Area inside = area.fromEdge ? (*area.fromEdge > 0 ? board.offset(-*area.fromEdge) : board) : areaOf(area.outline);
    if (!area.fromEdge && !board.empty()) { // without an edge nobody knows where the board ends
        inside = inside.intersect(board);
    }
    std::vector<Area> cuts;
    for (const Contour& cut : area.cuts) cuts.push_back(areaOf(cut));
    return cuts.empty() ? inside : inside.subtract(cuts);
}

struct Filler::State {
    // One area, as it would be filled now, and the fill that knows how it was the last time.
    struct Pour {
        CopperArea area;
        Area region;
        planar::Shape shape; // the same, for those that keep away from it
        double size = 0.0;   // of it
        bool onBoard = false; // its layer is

        struct Thing {
            Key key;
            const planar::Shape* shape;
            Length distance;
            planar::Join join;
            double angle;
        };
        std::vector<Thing> things; // by key, each once
        std::vector<Check::Near> pads; // that have to have spokes
        QByteArray from;

        planar::FillRules rules, filledRules;
        Area filledRegion;
        std::unique_ptr<planar::Fill> fill;
        std::map<Key, int> inFill;
        std::vector<int> free;
    };

    Check check;
    Design design;
    Area board;
    std::map<QUuid, Pour> pours;

    static bool isHigher(const Pour& a, const Pour& b) {
        if (a.area.order != b.area.order) return a.area.order > b.area.order;
        if (a.size != b.size) return a.size < b.size;
        return a.area.id < b.area.id;
    }

    // All that the copper depends on, and nothing else.
    void look(Pour& pour) const {
        const CopperArea& area = pour.area;
        pour.things.clear();
        pour.pads.clear();
        pour.rules = {area.narrowest,
                      area.net.isNull() ? planar::Islands::Keep : area.smallestIsland > 0 ? planar::Islands::BelowArea : planar::Islands::Remove,
                      static_cast<double>(area.smallestIsland) * static_cast<double>(area.smallestIsland)};
        const Bounds room = pour.region.bounds();
        if (pour.onBoard && !room.empty()) {
            const Length half = area.narrowest / 2 + 1000; // what the fill adds to a distance, and a little for curves
            const auto put = [&](const planar::Shape& shape, Length distance, planar::Join join, double angle = 0.0) {
                if (!meet(grown(planar::bounds(shape), distance + half), room)) {
                    return false;
                }
                Key key;
                key.add(shape), key.add(distance), key.add(static_cast<int>(join));
                if (join == planar::Join::Spokes) key.add(angle), key.add(area.spokes), key.add(area.spokeWidth);
                pour.things.push_back({key, &shape, distance, join, angle});
                return true;
            };
            for (const Check::Near& near : check.round(area, room)) {
                if (!near.isOwn) {
                    put(*near.shape, near.distance, planar::Join::Separate);
                    continue;
                }
                PadJoin join = PadJoin::Solid;
                if (near.piece.kind == Piece::Kind::Via) {
                    join = area.vias;
                } else if (near.piece.kind == Piece::Kind::Pad) {
                    join = near.isDrilled ? area.holes : area.pads;
                }
                if (join == PadJoin::None) {
                    put(*near.shape, near.distance, planar::Join::Separate);
                } else if (join == PadJoin::Solid) {
                    put(*near.shape, 0, planar::Join::Solid);
                } else if (put(*near.shape, area.spokeGap, planar::Join::Spokes, turnOf(area.spokeAngle + near.angle))) {
                    pour.pads.push_back(near);
                }
            }
            for (const auto& [id, other] : pours) {
                if (id != area.id && other.onBoard && other.area.layer == area.layer && !other.region.empty() && isHigher(other, pour)) {
                    if (const Length distance = check.distance(area, other.area); distance > 0) {
                        put(other.shape, distance, planar::Join::Separate);
                        std::erase_if(pour.pads, [&](const Check::Near& pad) { // they are its to go round
                            const Bounds box = planar::bounds(*pad.shape);
                            return other.region.contains({(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2});
                        });
                    }
                }
            }
            std::ranges::sort(pour.things, {}, &Pour::Thing::key);
            const auto twice = std::ranges::unique(pour.things, {}, &Pour::Thing::key);
            pour.things.erase(twice.begin(), twice.end());
        }

        Key from;
        from.add(kMethod);
        from.add(area.net);
        from.add(copperIndex(design.layout.stack, area.layer));
        from.add(pour.onBoard ? 1 : 0);
        from.add(pour.region);
        from.add(area.narrowest), from.add(area.smallestIsland);
        from.add(area.spokes), from.add(area.spokeWidth), from.add(area.fewestSpokes);
        for (const Pour::Thing& thing : pour.things) from.add(thing.key.one), from.add(thing.key.two);
        std::vector<Piece> pads;
        for (const Check::Near& near : pour.pads) pads.push_back(near.piece);
        std::ranges::sort(pads);
        for (const Piece& pad : pads) from.add(pad.id), from.add(pad.index);
        pour.from = from.text();
    }

    // Work on one area, which is cut up so that many threads can do that of all areas together.
    struct Job {
        Pour* pour = nullptr;
        std::shared_ptr<Filling> out = std::make_shared<Filling>();
        std::vector<const Pour::Thing*> missing;
        std::vector<planar::Fill::Mask> masks; // of these
        std::size_t parts = 0;                 // of the fill, that can be done now
        std::atomic_bool failed = false;
    };
    // Sizes may lead out of where there can be copper. Then the area has none, and the others are filled all the same.
    template <class F> static void safely(Job& job, F&& f) {
        if (job.failed) return;
        try {
            f();
        } catch (const std::exception& e) {
            if (!job.failed.exchange(true)) spdlog::warn("a copper area cannot be filled: {}", e.what());
        }
    }

    std::vector<std::shared_ptr<const Filling>> filled(const std::vector<Pour*>& pours, Stop stop, unsigned threads) const {
        std::vector<std::unique_ptr<Job>> jobs;
        for (Pour* pour : pours) {
            jobs.push_back(std::make_unique<Job>());
            jobs.back()->pour = pour;
        }
        const auto each = [&](auto&& f) {
            inThreads(jobs.size(), threads, [&](std::size_t i) {
                if (!isStopped(stop)) safely(*jobs[i], [&] { f(*jobs[i]); });
            });
        };
        // The same for f(job, i) with each i below its count, whichever area it belongs to.
        const auto together = [&](auto&& countOf, auto&& f) {
            std::vector<std::pair<Job*, std::size_t>> all;
            for (const auto& job : jobs) {
                for (std::size_t i = 0, count = countOf(*job); i < count; ++i) all.emplace_back(job.get(), i);
            }
            inThreads(all.size(), threads, [&](std::size_t i) {
                if (!isStopped(stop)) safely(*all[i].first, [&] { f(*all[i].first, all[i].second); });
            });
        };
        each([](Job& job) { compare(job); });
        together([](const Job& job) { return job.missing.size(); },
                 [](Job& job, std::size_t i) {
                     const Pour::Thing& thing = *job.missing[i];
                     const CopperArea& area = job.pour->area;
                     job.masks[i] = job.pour->fill->maskOf({*thing.shape, thing.distance, thing.join, area.spokeWidth, area.spokes, thing.angle});
                 });
        if (isStopped(stop)) return {}; // before a mask that is not made is put anywhere
        each([](Job& job) { put(job); });
        for (bool more = true; more && !isStopped(stop);) {
            more = false;
            for (const auto& job : jobs) {
                job->parts = job->pour->fill && !job->failed ? job->pour->fill->next() : 0;
                more = more || job->parts > 0;
            }
            together([](const Job& job) { return job.parts; }, [](Job& job, std::size_t i) { job.pour->fill->part(i); });
        }
        if (isStopped(stop)) return {};
        each([](Job& job) {
            if (job.pour->fill) {
                job.out->copper = job.pour->fill->result();
                job.out->weak = weakIn(*job.pour, job.out->copper);
            }
        });
        if (isStopped(stop)) return {};
        std::vector<std::shared_ptr<const Filling>> all;
        for (const auto& job : jobs) {
            if (job->failed) {
                job->pour->fill.reset();
                job->out->copper = {};
            }
            job->out->net = job->pour->area.net;
            job->out->layer = job->pour->area.layer;
            job->out->from = job->pour->from;
            all.push_back(std::move(job->out));
        }
        return all;
    }

    // What is different from the last time. The fill keeps what is far from that.
    static void compare(Job& job) {
        Pour& pour = *job.pour;
        if (!pour.onBoard || pour.region.empty()) {
            pour.fill.reset();
            return;
        }
        const auto same = [](const planar::FillRules& a, const planar::FillRules& b) {
            return a.minWidth == b.minWidth && a.islands == b.islands && a.threshold == b.threshold;
        };
        if (!pour.fill || !same(pour.rules, pour.filledRules) || !(pour.region == pour.filledRegion)) {
            pour.fill = std::make_unique<planar::Fill>(pour.region, pour.rules);
            pour.filledRules = pour.rules;
            pour.filledRegion = pour.region;
            pour.inFill.clear();
            pour.free.clear();
        }
        for (auto it = pour.inFill.begin(); it != pour.inFill.end();) {
            if (std::ranges::binary_search(pour.things, it->first, {}, &Pour::Thing::key)) {
                ++it;
            } else {
                pour.fill->remove(it->second);
                pour.free.push_back(it->second);
                it = pour.inFill.erase(it);
            }
        }
        for (const Pour::Thing& thing : pour.things) {
            if (!pour.inFill.contains(thing.key)) job.missing.push_back(&thing);
        }
        job.masks.resize(job.missing.size());
    }
    static void put(Job& job) {
        Pour& pour = *job.pour;
        if (!pour.fill) {
            return;
        }
        for (std::size_t i = 0; i < job.missing.size(); ++i) {
            int number = static_cast<int>(pour.inFill.size());
            if (!pour.free.empty()) {
                number = pour.free.back();
                pour.free.pop_back();
            }
            pour.fill->put(number, std::move(job.masks[i]));
            pour.inFill.emplace(job.missing[i]->key, number);
        }
    }

    // A spoke is there when there is copper in the middle of it, half over the gap and just beyond.
    static std::vector<WeakPad> weakIn(const Pour& pour, const Area& copper) {
        std::vector<WeakPad> weak;
        if (pour.pads.empty() || pour.area.fewestSpokes <= 0) {
            return weak;
        }
        const planar::Pieces pieces(copper), inside(pour.region);
        const auto gap = static_cast<double>(pour.area.spokeGap);
        const double beyond = gap + static_cast<double>(pour.area.narrowest) / 2.0 + 2000.0; // and what the fill rounds
        for (const Check::Near& pad : pour.pads) {
            const Bounds box = planar::bounds(*pad.shape);
            const Point middle{(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2};
            if (inside.at(middle) < 0) {
                continue; // it stands beside the area, or half in it, and is somebody else's to join
            }
            int left = 0;
            for (int i = 0; i < pour.area.spokes; ++i) {
                const double angle = pour.area.spokeAngle + pad.angle + 360.0 * i / pour.area.spokes;
                const auto isThere = [&](double away) { // this far from the edge of the pad
                    Length near = 0, far = box.high.x - box.low.x + box.high.y - box.low.y + static_cast<Length>(away) + 1;
                    while (far - near > 100) {
                        const Length half = (near + far) / 2;
                        const bool isFurther = planar::distance(*pad.shape, planar::Circle{middle + planar::turned({half, 0}, angle), 0}).nm > away;
                        (isFurther ? far : near) = half;
                    }
                    return pieces.at(middle + planar::turned({far, 0}, angle)) >= 0;
                };
                left += isThere(gap / 2.0) && isThere(beyond);
            }
            if (left < pour.area.fewestSpokes) {
                weak.push_back({pad.piece, middle, left});
            }
        }
        std::ranges::sort(weak, {}, &WeakPad::pad);
        return weak;
    }
};

Filler::Filler() : m(std::make_unique<State>()) {}
Filler::~Filler() = default;
Filler::Filler(Filler&&) noexcept = default;
Filler& Filler::operator=(Filler&&) noexcept = default;

bool Filler::follow(const Design& now, Stop stop) {
    m->check.follow(now);
    std::vector<Layer> cut; // where something is cut out of the copper that was not, or was
    const SharedMap<Drawing> was = m->design.layout.drawings;
    SharedMap<Drawing>::differences(was, now.layout.drawings, [&](const QUuid& id) {
        for (const Drawing* d : {was.find(id), now.layout.drawings.find(id)}) {
            if (d && d->negative) cut.push_back(d->print.layer);
        }
    });
    m->design = now;
    const Layout& layout = m->design.layout;
    Area board = boardOf(m->design);
    const bool moved = !(board == m->board);
    if (moved) {
        m->board = std::move(board);
    }
    std::erase_if(m->pours, [&](const auto& pour) { return !layout.areas.contains(pour.first); });
    std::vector<State::Pour*> all;
    for (const CopperArea& area : layout.areas) {
        const auto [it, isNew] = m->pours.try_emplace(area.id);
        State::Pour& pour = it->second;
        const CopperArea& was = pour.area;
        if (isNew || moved || std::ranges::find(cut, area.layer) != cut.end() || was.layer != area.layer || !(was.outline == area.outline) || was.fromEdge != area.fromEdge || was.cuts != area.cuts) {
            try {
                pour.region = boundaryOf(area, m->board);
                for (const Drawing& d : layout.drawings) {
                    if (d.negative && d.print.layer == area.layer) pour.region = pour.region.subtract(areaOf(d.print));
                }
            } catch (const std::exception& e) { // further out than there can be copper
                spdlog::warn("a copper area has no boundary: {}", e.what());
                pour.region = {};
            }
            pour.shape = pour.region;
            pour.size = pour.region.area();
        }
        pour.area = area;
        pour.onBoard = copperIndex(layout.stack, area.layer) >= 0;
        pour.from.clear();
        all.push_back(&pour);
    }
    inThreads(all.size(), std::thread::hardware_concurrency(), [&](std::size_t i) {
        if (!isStopped(stop)) m->look(*all[i]);
    });
    return !isStopped(stop);
}

bool Filler::isCurrent(const QUuid& area) const {
    const auto pour = m->pours.find(area);
    const auto filling = m->design.fillings.constFind(area);
    return pour != m->pours.end() && filling != m->design.fillings.cend() && *filling && !pour->second.from.isEmpty() &&
           (*filling)->from == pour->second.from;
}

bool Filler::fill(Fillings& fresh, Stop stop, unsigned threads) {
    std::vector<State::Pour*> work;
    for (auto& [id, pour] : m->pours) {
        if (!isCurrent(id)) work.push_back(&pour);
    }
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency());
    const std::vector<std::shared_ptr<const Filling>> done = m->filled(work, stop, threads);
    if (isStopped(stop) || done.size() != work.size()) {
        return false;
    }
    for (std::size_t i = 0; i < work.size(); ++i) fresh.insert(work[i]->area.id, done[i]);
    return true;
}

nlohmann::json toJson(const Fillings& fillings, const Layout& layout) {
    using namespace electrical::files;
    json all = json::array();
    for (const CopperArea* area : layout.areas.sorted()) {
        const auto filling = fillings.value(area->id);
        if (!filling || filling->from.isEmpty()) {
            continue;
        }
        json o{{"id", text(area->id)}, {"from", filling->from.toStdString()}, {"rings", json::array()}};
        for (const planar::Ring& ring : filling->copper.rings()) { // nanometres, each corner from the one before
            json::array_t numbers;
            numbers.reserve(2 * ring.size());
            Point last{};
            for (const Point p : ring) {
                numbers.push_back(p.x - last.x);
                numbers.push_back(p.y - last.y);
                last = p;
            }
            o["rings"].push_back(std::move(numbers));
        }
        for (const WeakPad& w : filling->weak) {
            o["weak"].push_back({{"part", text(w.pad.id)}, {"pad", w.pad.index}, {"at", mm(w.at)}, {"spokes", w.spokes}});
        }
        all.push_back(std::move(o));
    }
    return {{"areas", std::move(all)}};
}

Fillings fillingsFrom(const nlohmann::json& j, const Layout& layout) {
    using namespace electrical::files;
    Fillings all;
    try {
        each(j, "areas", [&](const json& o) {
            const QUuid area = id(o, "id");
            const CopperArea* of = layout.areas.find(area);
            if (!of) {
                return;
            }
            auto filling = std::make_shared<Filling>();
            filling->net = of->net;
            filling->layer = of->layer;
            filling->from = QByteArray::fromStdString(value<std::string>(o, "from", {}));
            std::vector<planar::Ring> rings;
            each(o, "rings", [&](const json& numbers) {
                planar::Ring& ring = rings.emplace_back();
                Point last{};
                for (std::size_t i = 0; numbers.is_array() && i + 1 < numbers.size(); i += 2) {
                    const auto x = numbers[i].get<Length>(), y = numbers[i + 1].get<Length>();
                    constexpr Length kMost = 2 * planar::kLimit;
                    if (std::max(x, y) > kMost || std::min(x, y) < -kMost) refuse("copper is too far out");
                    ring.push_back(last = last + Point{x, y});
                    if (std::max(std::abs(last.x), std::abs(last.y)) > planar::kLimit) refuse("copper is too far out");
                }
            });
            filling->copper = Area::clean(rings);
            each(o, "weak", [&](const json& w) {
                filling->weak.push_back({{Piece::Kind::Pad, id(w, "part"), value(w, "pad", 0)}, point(need(w, "at"), planar::kLimit), value(w, "spokes", 0)});
            });
            all.insert(area, std::move(filling));
        });
    } catch (const std::exception& e) {
        spdlog::warn("the copper in a file is left out: {}", e.what());
    }
    return all;
}

void fillAll(Design& design) {
    followForm(design);
    Filler filler;
    filler.follow(design);
    filler.fill(design.fillings);
    design.fillings.removeIf([&](const auto& filling) { return !design.layout.areas.contains(filling.key()); });
}

} // namespace bl::board
