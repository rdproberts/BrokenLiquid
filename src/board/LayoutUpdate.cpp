#include "board/LayoutUpdate.h"

#include "board/Check.h"
#include "board/Filling.h"
#include "board/PlaceBeside.h"
#include "board/Taken.h"
#include "core/NameOrder.h"

#include <QObject>

#include <algorithm>
#include <map>
#include <set>

namespace bl::board {
namespace {

using Pads = std::set<Piece>;

constexpr int kNamed = 4; // pins that a sentence names before it counts the rest

struct PinAt { // of a part on the board
    QUuid placement;
    QString pin;
};
struct Line { // what a difference is about, for doing it
    QList<PinAt> pins;
    QList<QUuid> copper;
};

// "R1.1, C3.2 and 7 more". Pins have been put in order.
QString listed(QStringList names) {
    if (const qsizetype more = names.size() - kNamed; more > 1) {
        return QObject::tr("%1 and %2 more").arg(names.first(kNamed).join(QLatin1String(", "))).arg(more);
    }
    const QString last = names.takeLast();
    return names.isEmpty() ? last : QObject::tr("%1 and %2").arg(names.join(QLatin1String(", ")), last);
}

QString quantity(int tracks, int vias, int areas) {
    QStringList all;
    const auto count = [&](int number, const QString& one, const QString& several) {
        if (number > 0) {
            all << (number == 1 ? one : several.arg(number));
        }
    };
    count(tracks, QObject::tr("1 track"), QObject::tr("%1 tracks"));
    count(vias, QObject::tr("1 via"), QObject::tr("%1 vias"));
    count(areas, QObject::tr("1 copper area"), QObject::tr("%1 copper areas"));
    return listed(std::move(all));
}

QString keyOf(const char* kind, const QUuid& id, const QUuid& other = {}) {
    const auto text = [](const QUuid& one) { return one.toString(QUuid::WithoutBraces); };
    return QLatin1String(kind) + QLatin1Char('/') + text(id) + (other.isNull() ? QString() : QLatin1Char('/') + text(other));
}

// The copper of a design, and what touches what. Found when it is asked for: most updates only concern a few nets.
class Contacts {
public:
    Contacts(const Design& design, const Check* check) : m_layout(design.layout), m_board(boardOf(design)), m_check(check) {
        if (!check) {
            m_made = std::make_unique<Check>();
            m_made->follow(design);
            m_check = m_made.get();
        }
    }

    const std::vector<Piece>& of(const QUuid& copper) {
        auto it = m_touching.find(copper);
        return it != m_touching.end() ? it->second : m_touching.emplace(copper, m_check->touching(copper)).first->second;
    }
    std::vector<Piece> at(Point at, Length size, Layer layer) const { return m_check->touching(at, size, layer); }
    const planar::Area& boundary(const CopperArea& area) {
        auto it = m_boundaries.find(area.id);
        return it != m_boundaries.end() ? it->second : m_boundaries.emplace(area.id, boundaryOf(area, m_board)).first->second;
    }
    // The areas of a net that a place of it lies in; no layer: a via, which goes through all of them.
    std::vector<QUuid> areasAt(const QUuid& net, Point at, std::optional<Layer> layer) {
        std::vector<QUuid> all;
        for (const CopperArea& area : m_layout.areas) {
            if (area.net == net && (!layer || area.layer == *layer) && boundary(area).contains(at)) {
                all.push_back(area.id);
            }
        }
        return all;
    }
    const Track* track(const QUuid& id) const { return m_layout.tracks.find(id); }
    const Via* via(const QUuid& id) const { return m_layout.vias.find(id); }
    QUuid net(const QUuid& id) const {
        const Track* t = track(id);
        const Via* v = t ? nullptr : via(id);
        return t ? t->net : v ? v->net : QUuid();
    }
    std::vector<QUuid> areasOf(const QUuid& id) {
        const Track* t = track(id);
        if (!t) {
            const Via* v = via(id);
            return v ? areasAt(v->net, v->at, {}) : std::vector<QUuid>();
        }
        std::vector<QUuid> all = areasAt(t->net, t->from, t->layer);
        for (const QUuid& area : areasAt(t->net, t->to, t->layer)) {
            if (std::ranges::find(all, area) == all.end()) {
                all.push_back(area);
            }
        }
        return all;
    }
    // Tracks and vias that hang together without a pad or an area between them, in order.
    std::vector<QUuid> run(const QUuid& from, const QSet<QUuid>& without) {
        std::set<QUuid> seen{from};
        std::vector<QUuid> queue{from};
        while (!queue.empty()) {
            const QUuid id = queue.back();
            queue.pop_back();
            for (const Piece& other : of(id)) {
                if (other.kind != Piece::Kind::Pad && net(other.id) == net(from) && !without.contains(other.id) && seen.insert(other.id).second) {
                    queue.push_back(other.id);
                }
            }
        }
        return {seen.begin(), seen.end()};
    }

private:
    Layout m_layout;
    planar::Area m_board;
    const Check* m_check;
    std::unique_ptr<Check> m_made;
    std::map<QUuid, std::vector<Piece>> m_touching;
    std::map<QUuid, planar::Area> m_boundaries;
};

// To which net copper belongs, by what it touches.
struct Verdict {
    enum class Is { Own, Goes, Lost, Between }; // Lost: it leads to pins without a net, or its net is gone. Between: to several nets
    Is is = Is::Own;
    QUuid to;
};
struct Votes {
    std::map<QUuid, Pads> pads; // by the net they are on now; null: on none
    std::set<QUuid> areas;      // nets of areas it lies in
};
Verdict verdictOn(const Votes& votes, const QUuid& own, bool isAlive, const QList<QUuid>& heirs) {
    using Is = Verdict::Is;
    std::set<QUuid> nets;
    for (const auto& [net, pads] : votes.pads) {
        nets.insert(net);
    }
    if (nets.empty()) {
        nets = votes.areas;
        if (!isAlive) {
            nets.erase(own);
        }
    }
    if (nets.empty()) {
        return isAlive || own.isNull() ? Verdict{Is::Own, own} : heirs.size() == 1 ? Verdict{Is::Goes, heirs.first()} : Verdict{heirs.isEmpty() ? Is::Lost : Is::Between, {}};
    }
    if (nets.contains(QUuid())) {
        return {own.isNull() && nets.size() == 1 ? Is::Own : Is::Lost, {}};
    }
    if (nets.size() > 1) {
        return {Is::Between, {}};
    }
    return {*nets.begin() == own ? Is::Own : Is::Goes, *nets.begin()};
}

} // namespace

const LayoutDifference* LayoutComparison::find(const QString& key) const {
    const auto it = std::ranges::find(list, key, &LayoutDifference::key);
    return it == list.end() ? nullptr : &*it;
}

struct LayoutUpdate::State {
    Design design;
    Parts parts; // of it
    LayoutComparison found;
    QHash<QString, Line> lines; // by their key
    QSet<QUuid> alive;          // the nets of the circuit
    const Check* check = nullptr; // somebody else's
    std::unique_ptr<Contacts> known;
    struct PadAt {
        Piece piece;
        Point at;
        bool isThrough = false, bottom = false;
    };
    std::vector<PadAt> pads; // all, once an area asks

    Contacts& contacts() {
        if (!known) {
            known = std::make_unique<Contacts>(design, check);
        }
        return *known;
    }
    QUuid netOf(const Piece& pad) const { // as the board has it
        const Placement* p = design.layout.placements.find(pad.id);
        return p && p->taken && pad.index < p->taken->pads.size() ? p->taken->pads[pad.index].net : QUuid();
    }
    QList<QUuid> heirsOf(const QUuid& net) const {
        const TakenNet* taken = design.layout.nets.find(net);
        return taken ? taken->heirs : QList<QUuid>();
    }
    // As the circuit calls it now, or as it was called when it is gone.
    QString nameOf(const Piece& pad) const {
        const Placement& p = *design.layout.placements.find(pad.id);
        const Component* c = parts.component(p.component);
        return (c ? referenceOf(design.circuit, *c, p.path) : referenceOf(design, p)) + QLatin1Char('.') + p.taken->pads.value(pad.index).pin;
    }
    QStringList namesOf(const Pads& pads) const {
        QStringList names;
        for (const Piece& pad : pads) {
            names << nameOf(pad);
        }
        std::ranges::sort(names, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
        names.removeDuplicates();
        return names;
    }

    // --- what is different -----------------------------------------------------------------------------

    void compare() {
        for (const Net& net : std::as_const(design.circuit).nets) {
            alive.insert(net.id);
        }
        QHash<QUuid, QString> names; // as the circuit has them, and for the others as they were
        for (const TakenNet& net : std::as_const(design.layout).nets) {
            names.insert(net.id, net.name);
        }
        for (const Net& net : std::as_const(design.circuit).nets) {
            names.insert(net.id, net.name);
        }
        std::vector<std::pair<QString, LayoutDifference>> all; // with what they are sorted by
        const auto add = [&](const QString& by, LayoutDifference d, Line line = {}) {
            lines.insert(d.key, std::move(line));
            all.emplace_back(by, std::move(d));
        };
        using Kind = LayoutDifference::Kind;
        using Ready = LayoutDifference::Ready;

        for (const PartUse& use : parts.waiting()) {
            const TakenPart part = parts.now(use.path, *use.component);
            LayoutDifference d{.kind = Kind::NewPart, .key = keyOf("new", placementId(use)), .component = use.component->id, .path = use.path};
            QStringList what{part.value, part.footprint};
            what.removeAll(QString());
            d.now = what.join(QLatin1String(", "));
            d.text = d.now.isEmpty() ? QObject::tr("%1 is not on the board yet").arg(part.reference) : QObject::tr("%1 is not on the board yet: %2").arg(part.reference, d.now);
            if (!part.shape) {
                d.ready = Ready::No;
                d.note = QObject::tr("It has no footprint yet. Choose one in the circuit, and it can be put beside the board.");
            } else {
                d.note = QObject::tr("It is put beside the board.");
            }
            add(part.reference, std::move(d));
        }

        QSet<PinRef> uses; // without a number
        for (const PartUse& use : usesOf(design.circuit)) {
            uses.insert({use.path, use.component->id, {}});
        }
        std::map<std::pair<QUuid, QUuid>, std::pair<Pads, Line>> moved; // pads, by the net they were and are on
        QSet<QUuid> held; // nets of pads
        for (const Placement* p : design.layout.placements.sorted()) {
            const TakenPart& was = *p->taken;
            for (const TakenPad& pad : was.pads) {
                held.insert(pad.net);
            }
            LayoutDifference d{.placement = p->id, .component = p->component, .path = p->path, .things = {{Piece::Kind::Room, p->id}}};
            const Component* c = uses.contains({p->path, p->component, {}}) ? parts.component(p->component) : nullptr;
            if (!c) {
                d.kind = Kind::GonePart;
                d.key = keyOf("gone", p->id);
                d.locked = p->locked;
                d.before = was.reference;
                d.text = QObject::tr("%1 is gone").arg(was.reference);
                d.note = p->locked ? QObject::tr("It is locked, so it only leaves the board when you tick it.") : QObject::tr("It leaves the board.");
                add(was.reference, std::move(d));
                continue;
            }
            const TakenPart is = parts.now(p->path, *c);
            if (was == is) {
                continue;
            }
            const auto part = [&](Kind kind, const char* key, const QString& before, const QString& now, const QString& text) {
                LayoutDifference one = d;
                one.kind = kind;
                one.key = keyOf(key, p->id);
                one.before = before;
                one.now = now;
                one.text = text;
                return one;
            };
            const bool sameShape = was.shape == is.shape || (was.shape && is.shape && *was.shape == *is.shape);
            const bool samePins = std::ranges::equal(was.pads, is.pads, {}, &TakenPad::pin, &TakenPad::pin);
            if (was.footprint != is.footprint || !sameShape || (is.shape && !samePins)) {
                LayoutDifference one = part(Kind::Footprint, "footprint", was.footprint, is.footprint,
                                      was.footprint != is.footprint && !is.footprint.isEmpty()
                                          ? QObject::tr("%1 has another footprint: %2 instead of %3").arg(is.reference, is.footprint, was.footprint)
                                      : is.footprint.isEmpty() ? QObject::tr("%1 has no footprint any more").arg(is.reference)
                                      : !sameShape             ? QObject::tr("%1: the footprint %2 looks different").arg(is.reference, is.footprint)
                                                               : QObject::tr("%1: other pins are on the pads of %2").arg(is.reference, is.footprint));
                if (!is.shape) {
                    one.ready = Ready::No;
                    one.note = QObject::tr("Until it gets one, the board keeps the one it has.");
                } else {
                    one.note = QObject::tr("It keeps its place, and the tracks to the pads that are still there.");
                }
                add(is.reference, std::move(one));
            }
            if (was.value != is.value) {
                add(is.reference, part(Kind::Value, "value", was.value, is.value,
                                       was.value.isEmpty()  ? QObject::tr("%1 has the value %2").arg(is.reference, is.value)
                                       : is.value.isEmpty() ? QObject::tr("%1 has no value any more, it was %2").arg(is.reference, was.value)
                                                            : QObject::tr("%1: %2 instead of %3").arg(is.reference, is.value, was.value)));
            }
            if (was.reference != is.reference) {
                add(is.reference, part(Kind::Reference, "reference", was.reference, is.reference,
                                       QObject::tr("%1 is called %2 now").arg(was.reference, is.reference)));
            }
            for (int i = 0; i < was.pads.size(); ++i) {
                const TakenPad& pad = was.pads[i];
                const QUuid net = pad.pin.isEmpty() ? QUuid() : parts.net({p->path, p->component, pad.pin});
                if (net != pad.net) {
                    auto& [pads, line] = moved[{pad.net, net}];
                    pads.insert({Piece::Kind::Pad, p->id, i});
                    line.pins.append({p->id, pad.pin});
                }
            }
        }
        for (auto& [nets, what] : moved) {
            const auto& [from, to] = nets;
            const QStringList pins = namesOf(what.first);
            LayoutDifference d{.kind = Kind::Pins, .key = keyOf("pins", from) + QLatin1Char('/') + (to.isNull() ? QStringLiteral("none") : to.toString(QUuid::WithoutBraces)), .from = from, .to = to};
            d.things.assign(what.first.begin(), what.first.end());
            d.before = names.value(from);
            d.now = names.value(to);
            const bool one = pins.size() == 1;
            d.text = to.isNull()     ? (one ? QObject::tr("%1 leaves %2 and is on no net") : QObject::tr("%1 leave %2 and are on no net")).arg(listed(pins), d.before)
                     : from.isNull() ? (one ? QObject::tr("%1 goes to %2") : QObject::tr("%1 go to %2")).arg(listed(pins), d.now)
                                     : (one ? QObject::tr("%1 goes from %2 to %3") : QObject::tr("%1 go from %2 to %3")).arg(listed(pins), d.before, d.now);
            add(pins.first(), std::move(d), std::move(what.second));
        }
        for (const TakenNet* net : design.layout.nets.sorted()) {
            if (alive.contains(net->id) && names.value(net->id) != net->name) {
                LayoutDifference d{.kind = Kind::NetName, .key = keyOf("name", net->id), .from = net->id, .to = net->id};
                d.before = net->name;
                d.now = names.value(net->id);
                d.text = QObject::tr("The net %1 is called %2 now").arg(d.before, d.now);
                add(d.now, std::move(d));
            }
        }
        compareCopper(held, names, add);

        std::ranges::stable_sort(all, [](const auto& a, const auto& b) {
            const int order = a.second.kind == b.second.kind ? compareNames(a.first, b.first) : a.second.kind < b.second.kind ? -1 : 1;
            return order != 0 ? order < 0 : a.second.key < b.second.key;
        });
        for (auto& [by, d] : all) {
            found.list.push_back(std::move(d));
        }
    }

    // Copper whose net is gone, and what an update has left as it was because it leads to several nets.
    template <class F> void compareCopper(const QSet<QUuid>& held, const QHash<QUuid, QString>& names, F&& add) {
        const Layout& layout = design.layout;
        std::set<QUuid> seeds, areas;
        const QSet<QUuid> unclear(layout.unclear.begin(), layout.unclear.end());
        const auto isOpen = [&](const auto& copper) {
            return !copper.net.isNull() && ((!alive.contains(copper.net) && !held.contains(copper.net)) || unclear.contains(copper.id));
        };
        const auto pick = [&](const auto& all, std::set<QUuid>& to) {
            for (const auto& copper : all) {
                if (isOpen(copper)) {
                    to.insert(copper.id);
                }
            }
        };
        if (!layout.nets.isEmpty() || !unclear.isEmpty()) {
            pick(layout.tracks, seeds), pick(layout.vias, seeds), pick(layout.areas, areas);
        }
        if (seeds.empty() && areas.empty()) {
            return;
        }
        Contacts& all = contacts();
        struct Group {
            Verdict verdict;
            QUuid from;
            int tracks = 0, vias = 0, areas = 0;
            std::vector<Piece> things;
            Votes votes;
        };
        std::map<QString, Group> groups;
        const auto put = [&](const Verdict& verdict, const QUuid& from, const QUuid& least, const std::vector<QUuid>& run, bool isArea, const Votes& votes) {
            Group& group = groups[verdict.is == Verdict::Is::Goes ? keyOf("copper", from, verdict.to) : keyOf("unclear", least)];
            group.verdict = verdict;
            group.from = from;
            group.votes = votes;
            for (const QUuid& id : run) {
                const bool isTrack = !isArea && all.track(id);
                (isArea ? group.areas : isTrack ? group.tracks : group.vias) += 1;
                group.things.push_back({isArea ? Piece::Kind::Area : isTrack ? Piece::Kind::Track : Piece::Kind::Via, id});
            }
        };
        const auto now = [&](const Piece& pad) { return std::optional(netOf(pad)); };
        while (!seeds.empty()) {
            const std::vector<QUuid> run = all.run(*seeds.begin(), {});
            for (const QUuid& id : run) {
                seeds.erase(id);
            }
            const QUuid own = all.net(run.front());
            const Votes votes = votesOf(run, now, true, {});
            const Verdict verdict = verdictOn(votes, own, alive.contains(own), heirsOf(own));
            if (verdict.is != Verdict::Is::Own) {
                put(verdict, own, run.front(), run, false, votes);
            }
        }
        for (const QUuid& id : areas) {
            const CopperArea& area = *layout.areas.find(id);
            if (alive.contains(area.net)) {
                continue; // somebody has given it one, or a pad has it again
            }
            const QList<QUuid> heirs = heirsOf(area.net);
            const Votes votes = votesOf(area, [&](const Piece& pad) { return heirs.contains(netOf(pad)) ? now(pad) : std::nullopt; });
            put(verdictOn(votes, area.net, false, heirs), area.net, id, {id}, true, votes);
        }
        for (auto& [key, group] : groups) {
            using Is = Verdict::Is;
            const QString name = names.value(group.from), copper = quantity(group.tracks, group.vias, group.areas);
            const bool one = group.things.size() == 1;
            LayoutDifference d{.kind = LayoutDifference::Kind::Copper, .key = key, .from = group.from, .to = group.verdict.to, .things = std::move(group.things)};
            d.before = name;
            Pads pads;
            QStringList nets;
            for (const auto& [net, some] : group.votes.pads) {
                pads.insert(some.begin(), some.end());
                nets << (net.isNull() ? QObject::tr("no net") : names.value(net));
            }
            std::ranges::sort(nets, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
            if (group.verdict.is == Is::Goes) {
                d.now = names.value(group.verdict.to);
                d.text = (one ? QObject::tr("%1 of %2 goes to %3") : QObject::tr("%1 of %2 go to %3")).arg(copper, name, d.now);
            } else if (group.verdict.is == Is::Lost && pads.empty()) {
                d.ready = group.areas > 0 ? LayoutDifference::Ready::No : LayoutDifference::Ready::WithTracks;
                d.text = (one ? QObject::tr("%1 belongs to %2, which is gone") : QObject::tr("%1 belong to %2, which is gone")).arg(copper, name);
                d.note = group.areas > 0 ? QObject::tr("Give it another net, or delete it.") : QObject::tr("Lead it to a pad, delete it, or have the tracks of what is gone taken away.");
            } else if (group.verdict.is == Is::Lost) {
                d.ready = LayoutDifference::Ready::WithTracks;
                d.text = (one ? QObject::tr("%1 of %2 leads to %3") : QObject::tr("%1 of %2 lead to %3")).arg(copper, name, listed(namesOf(group.votes.pads.at(QUuid()))));
                d.note = QObject::tr("There is no net on these pins. Delete the copper, or have the tracks of what is gone taken away.");
            } else if (pads.empty()) {
                d.ready = LayoutDifference::Ready::No;
                d.text = (one ? QObject::tr("%1 belongs to %2, of which several nets were made") : QObject::tr("%1 belong to %2, of which several nets were made")).arg(copper, name);
                d.note = QObject::tr("Give it the right one, or delete it.");
            } else {
                d.ready = LayoutDifference::Ready::No;
                d.text = (one ? QObject::tr("%1 of %2 joins %3") : QObject::tr("%1 of %2 join %3")).arg(copper, name, listed(nets));
                d.note = QObject::tr("It touches %1. Take away the piece between the nets, and update again.").arg(listed(namesOf(pads)));
            }
            Line line;
            for (const Piece& piece : d.things) {
                line.copper.append(piece.id);
            }
            for (const Piece& pad : pads) {
                d.things.push_back(pad);
            }
            add(name, std::move(d), std::move(line));
        }
    }

    // --- to which net copper belongs -------------------------------------------------------------------

    // `now` says on which net a pad is, or that it is gone. Pads of other nets than the copper's own only count when `any` does:
    // too near to something is another matter.
    template <class F> Votes votesOf(const std::vector<QUuid>& run, F&& now, bool any, const QHash<QUuid, QUuid>& areas) {
        Votes votes;
        const QUuid own = contacts().net(run.front());
        for (const QUuid& id : run) {
            for (const Piece& other : contacts().of(id)) {
                if (other.kind == Piece::Kind::Pad && (any || netOf(other) == own)) {
                    if (const std::optional<QUuid> net = now(other)) {
                        votes.pads[*net].insert(other);
                    }
                }
            }
            for (const QUuid& area : contacts().areasOf(id)) {
                votes.areas.insert(areas.value(area, own));
            }
        }
        return votes;
    }
    template <class F> Votes votesOf(const CopperArea& area, F&& now) {
        Votes votes;
        const planar::Area& inside = contacts().boundary(area);
        if (pads.empty()) {
            for (const Placement& p : std::as_const(design.layout).placements) {
                for (const PlacedPad& pad : parts.pads(p)) {
                    pads.push_back({{Piece::Kind::Pad, p.id, pad.index}, pad.pad.at, pad.pad.hole.has_value(), pad.pad.bottom});
                }
            }
        }
        for (const PadAt& pad : pads) {
            if (pad.isThrough || (area.layer.inner == 0 && pad.bottom == area.layer.bottom)) {
                if (const std::optional<QUuid> net = now(pad.piece); net && !net->isNull() && inside.contains(pad.at)) {
                    votes.pads[*net].insert(pad.piece);
                }
            }
        }
        return votes;
    }

    // --- doing it --------------------------------------------------------------------------------------

    // Takes copper away from these pads on, back to the next pad, branch or area. Returns what is gone.
    QSet<QUuid> cutBack(const Pads& lost, const std::set<QUuid>& copper) {
        Contacts& all = contacts();
        QSet<QUuid> gone;
        const auto holds = [&](const Piece& other, const QUuid& net) {
            return other.kind == Piece::Kind::Pad ? !lost.contains(other) : all.net(other.id) == net && !gone.contains(other.id);
        };
        const auto isLoose = [&](const QUuid& id) {
            if (const Via* via = all.via(id)) {
                if (via->locked) {
                    return false;
                }
                const auto& around = all.of(id);
                const auto left = std::ranges::count_if(around, [&](const Piece& other) { return holds(other, via->net); });
                return left < std::ssize(around) && left + std::ssize(all.areasOf(id)) <= 1;
            }
            const Track& track = *all.track(id);
            if (track.locked) {
                return false;
            }
            const auto near = [&](Point at) {
                std::vector<Piece> touching = all.at(at, track.width, track.layer);
                std::erase_if(touching, [&](const Piece& other) {
                    return other.id == id || (other.kind != Piece::Kind::Pad && all.net(other.id) != track.net);
                });
                return touching;
            };
            const std::vector<Piece> atFrom = near(track.from), atTo = near(track.to);
            const auto isOpen = [&](Point at, const std::vector<Piece>& here, const std::vector<Piece>& there) {
                return !here.empty() && std::ranges::none_of(here, [&](const Piece& piece) { return holds(piece, track.net); }) &&
                       all.areasAt(track.net, at, track.layer).empty() &&
                       // Something that begins half-way along it needs it still.
                       std::ranges::all_of(all.of(id), [&](const Piece& piece) {
                           return !holds(piece, track.net) || std::ranges::find(there, piece) != there.end();
                       });
            };
            return isOpen(track.from, atFrom, atTo) || isOpen(track.to, atTo, atFrom);
        };
        std::vector<QUuid> queue;
        for (const QUuid& id : copper) {
            if (std::ranges::any_of(all.of(id), [&](const Piece& other) { return lost.contains(other); })) {
                queue.push_back(id);
            }
        }
        while (!queue.empty()) {
            const QUuid id = queue.back();
            queue.pop_back();
            if (gone.contains(id) || !isLoose(id)) {
                continue;
            }
            gone.insert(id);
            for (const Piece& other : all.of(id)) {
                if (other.kind != Piece::Kind::Pad && all.net(other.id) == all.net(id)) {
                    queue.push_back(other.id);
                }
            }
        }
        return gone;
    }

    Result apply(const Wish& wish) {
        Result result{.design = design};
        Layout& layout = result.design.layout;
        using Kind = LayoutDifference::Kind;
        using Ready = LayoutDifference::Ready;
        std::vector<const LayoutDifference*> agreed;
        for (const LayoutDifference& d : found.list) {
            const bool can = d.ready == Ready::Yes || (d.ready == Ready::WithTracks && wish.takeTracks);
            if (can && (wish.only ? wish.only->contains(d.key) : !d.locked)) {
                agreed.push_back(&d);
                result.done.insert(d.key);
            }
        }
        if (agreed.empty()) {
            return result;
        }

        // The parts that are there already.
        QHash<QUuid, TakenPart> changed;
        const auto part = [&](const QUuid& placement) -> TakenPart& {
            auto it = changed.find(placement);
            return it != changed.end() ? *it : *changed.insert(placement, *design.layout.placements.find(placement)->taken);
        };
        QSet<QUuid> reshaped;
        std::vector<PartUse> fresh;
        QSet<QUuid> concerned; // nets whose copper has to be looked at
        std::set<QUuid> asked; // copper
        for (const LayoutDifference* d : agreed) {
            if (d->kind == Kind::GonePart) {
                layout.placements.remove(d->placement);
            } else if (d->kind == Kind::NewPart) {
                fresh.push_back({d->path, parts.component(d->component)});
            } else if (d->kind == Kind::Value) {
                part(d->placement).value = d->now;
            } else if (d->kind == Kind::Reference) {
                part(d->placement).reference = d->now;
            } else if (d->kind == Kind::NetName) {
                layout.nets.remove(d->from);
            } else if (d->kind == Kind::Copper) {
                const auto& copper = lines.value(d->key).copper;
                asked.insert(copper.begin(), copper.end());
                concerned.insert(d->from);
            } else if (d->kind == Kind::Footprint) {
                TakenPart& p = part(d->placement);
                TakenPart is = parts.now(d->path, *parts.component(d->component));
                for (TakenPad& pad : is.pads) { // what is agreed for the pins is another matter
                    const auto was = std::ranges::find(p.pads, pad.pin, &TakenPad::pin);
                    pad.net = was != p.pads.end() ? was->net : pad.net;
                }
                p.footprint = is.footprint;
                p.shape = is.shape;
                p.pads = is.pads;
                reshaped.insert(d->placement);
            }
        }
        for (const LayoutDifference* d : agreed) {
            if (d->kind == Kind::Pins) {
                for (const PinAt& at : std::as_const(lines[d->key].pins)) {
                    for (TakenPad& pad : part(at.placement).pads) {
                        pad.net = pad.pin == at.pin ? d->to : pad.net;
                    }
                }
            }
        }
        for (const auto& [id, now] : changed.asKeyValueRange()) {
            layout.placements.edit(id, [&](Placement& p) { p.taken = std::make_shared<const TakenPart>(now); });
        }

        // Which net a pad of before is on now; none: it is gone.
        const auto now = [&](const Piece& pad) -> std::optional<QUuid> {
            const Placement *was = design.layout.placements.find(pad.id), *is = layout.placements.find(pad.id);
            if (!is) {
                return {};
            }
            if (!reshaped.contains(pad.id)) {
                return is->taken->pads[pad.index].net;
            }
            const QString number = was->taken->shape->pads[pad.index].number;
            for (int i = 0; i < is->taken->pads.size(); ++i) {
                if (!number.isEmpty() && is->taken->shape->pads[i].number == number) {
                    return is->taken->pads[i].net;
                }
            }
            return {};
        };
        Pads lost; // that something was led to, and that are gone or on no net now
        std::set<QUuid> touched; // parts with a pad on another net
        QSet<QUuid> led;
        const auto look = [&](const QUuid& placement) {
            const auto& pads = design.layout.placements.find(placement)->taken->pads;
            for (int i = 0; i < pads.size(); ++i) {
                const Piece pad{Piece::Kind::Pad, placement, i};
                const std::optional<QUuid> net = now(pad);
                if (net ? *net != pads[i].net : !alive.contains(pads[i].net)) {
                    concerned.insert(pads[i].net);
                    touched.insert(placement);
                }
                if (!pads[i].net.isNull() && (!net || net->isNull())) {
                    lost.insert(pad);
                    led.insert(pads[i].net);
                }
            }
        };
        for (const LayoutDifference* d : agreed) {
            if (d->kind == Kind::GonePart) {
                look(d->placement);
            }
            for (const Piece& piece : d->things) { // copper that leads to a pin without a net
                if (d->kind == Kind::Copper && piece.kind == Piece::Kind::Pad && netOf(piece).isNull()) {
                    lost.insert(piece);
                    led.insert(d->from);
                }
            }
        }
        for (const QUuid& id : changed.keys()) {
            look(id);
        }
        std::set<QUuid> waiting; // copper of which it is known where it goes, but that nobody has agreed to
        if (!concerned.isEmpty()) {
            const auto again = [&](const auto& all) { // what was left unclear may be clear now
                for (const auto& copper : all) {
                    if (layout.unclear.contains(copper.id) || layout.nets.contains(copper.net)) {
                        concerned.insert(copper.net);
                    }
                }
            };
            if (!layout.unclear.isEmpty() || !layout.nets.isEmpty()) {
                again(design.layout.tracks), again(design.layout.vias), again(design.layout.areas);
            }
            for (const LayoutDifference& d : found.list) {
                if (d.kind == Kind::Copper && d.ready == Ready::Yes && !result.done.contains(d.key)) {
                    const auto& copper = lines.value(d.key).copper;
                    waiting.insert(copper.begin(), copper.end());
                }
            }
        }
        QSet<QUuid> gone;
        if (wish.takeTracks && !lost.empty()) {
            gone = cutBack(lost, piecesOn(led));
        }
        if (!concerned.isEmpty()) {
            followPads(result, {concerned, touched, asked, waiting}, now, gone, wish.takeTracks);
        }
        for (const QUuid& id : gone) {
            layout.tracks.remove(id);
            layout.vias.remove(id);
        }
        result.taken = static_cast<int>(gone.size());
        leadToPads(result, reshaped, gone);
        result.placed = placeBeside(result.design, fresh);
        if (result.placed.size() < fresh.size()) { // there was no room
            for (const LayoutDifference* d : agreed) {
                if (d->kind == Kind::NewPart && !layout.placements.contains(placementId({d->path, parts.component(d->component)}))) {
                    result.done.remove(d->key);
                }
            }
        }
        takeNew(result.design);
        tidyNets(result.design);
        return result;
    }

    std::set<QUuid> piecesOn(const QSet<QUuid>& nets) const {
        std::set<QUuid> all;
        const auto pick = [&](const auto& copper) {
            for (const auto& one : copper) {
                if (nets.contains(one.net)) {
                    all.insert(one.id);
                }
            }
        };
        pick(design.layout.tracks), pick(design.layout.vias);
        return all;
    }

    struct Concerned {
        QSet<QUuid> nets;        // whose pads have changed
        std::set<QUuid> touched; // the parts these are of
        std::set<QUuid> asked;   // copper that somebody has agreed to
        std::set<QUuid> waiting; // and that nobody has
    };
    // Gives copper of these nets the net it touches now, and notes what is not clear.
    template <class F> void followPads(Result& result, const Concerned& what, F&& now, QSet<QUuid>& gone, bool takeTracks) {
        const auto& [nets, touched, asked, waiting] = what;
        Layout& layout = result.design.layout;
        QSet<QUuid> held = alive;
        for (const Placement& p : std::as_const(layout).placements) {
            for (const TakenPad& pad : p.taken ? p.taken->pads : QList<TakenPad>()) {
                held.insert(pad.net);
            }
        }
        const QSet<QUuid> before(layout.unclear.begin(), layout.unclear.end());
        QSet<QUuid> unclear = before;
        const auto isKept = [&](const Verdict& verdict) { return verdict.is == Verdict::Is::Lost || verdict.is == Verdict::Is::Between; };
        const auto give = [&](const std::vector<QUuid>& run, const Verdict& verdict) {
            const QUuid own = contacts().net(run.front());
            if (verdict.is == Verdict::Is::Lost && takeTracks && !held.contains(own)) {
                for (const QUuid& id : run) { // the net is gone, and with it all that it was for
                    const Track* track = layout.tracks.find(id);
                    if (track ? !track->locked : !layout.vias.find(id)->locked) {
                        gone.insert(id);
                    }
                }
            }
            for (const QUuid& id : run) {
                unclear.remove(id);
                if (gone.contains(id)) {
                    continue;
                }
                if (isKept(verdict)) {
                    unclear.insert(id);
                    result.unclear.push_back({contacts().track(id) ? Piece::Kind::Track : Piece::Kind::Via, id});
                } else if (verdict.is == Verdict::Is::Goes) {
                    layout.tracks.edit(id, [&](Track& t) { t.net = verdict.to; });
                    layout.vias.edit(id, [&](Via& v) { v.net = verdict.to; });
                }
            }
        };

        // Of a net that is still there only the copper at the changed pads is looked at. All of it: when the net is gone, when some of it
        // was unclear, and when an area has no pad of the net left.
        QSet<QUuid> whole;
        std::map<QUuid, Votes> ofAreas;
        for (const QUuid& net : nets) {
            if (!held.contains(net)) {
                whole.insert(net);
            }
        }
        const auto look = [&](const QUuid& copper) {
            const CopperArea* area = design.layout.areas.find(copper);
            whole.insert(area ? area->net : contacts().net(copper));
        };
        std::ranges::for_each(before, look);
        std::ranges::for_each(asked, look);
        for (const CopperArea& area : std::as_const(design.layout).areas) {
            if (area.net.isNull() || !nets.contains(area.net) || waiting.contains(area.id)) {
                continue;
            }
            const QList<QUuid> heirs = heirsOf(area.net);
            const Votes& votes = ofAreas[area.id] = votesOf(area, [&](const Piece& pad) -> std::optional<QUuid> {
                const auto net = now(pad);
                return netOf(pad) == area.net || (net && heirs.contains(*net)) ? net : std::nullopt;
            });
            if (!votes.pads.contains(area.net)) {
                whole.insert(area.net);
            }
        }
        std::set<QUuid> left = piecesOn(whole.intersect(nets));
        for (const QUuid& part : touched) {
            for (const Piece& copper : contacts().of(part)) {
                if (copper.kind != Piece::Kind::Pad && nets.contains(contacts().net(copper.id))) {
                    left.insert(copper.id);
                }
            }
        }

        std::vector<std::vector<QUuid>> open; // runs without a pad
        std::vector<std::pair<std::vector<QUuid>, QUuid>> decided;
        while (!left.empty()) {
            const QUuid first = *left.begin();
            if (gone.contains(first)) {
                left.erase(first);
                continue;
            }
            const std::vector<QUuid> run = contacts().run(first, gone);
            bool any = false, waits = false;
            for (const QUuid& id : run) {
                left.erase(id);
                any = any || asked.contains(id) || before.contains(id);
                waits = waits || waiting.contains(id);
            }
            if (waits) {
                continue;
            }
            const QUuid own = contacts().net(first);
            const Votes votes = votesOf(run, now, any, {});
            if (own.isNull()) { // drawn without a net: it only follows pads that had none either
                if (votes.pads.size() == 1 && !votes.pads.begin()->first.isNull()) {
                    give(run, {Verdict::Is::Goes, votes.pads.begin()->first});
                }
                continue;
            }
            if (votes.pads.empty()) {
                open.push_back(run);
                continue;
            }
            const Verdict verdict = verdictOn(votes, own, held.contains(own), heirsOf(own));
            give(run, verdict);
            if (!isKept(verdict)) {
                decided.emplace_back(run, verdict.is == Verdict::Is::Goes ? verdict.to : own);
            }
        }
        QHash<QUuid, QUuid> filled; // the nets of the areas
        for (const CopperArea* area : design.layout.areas.sorted()) {
            const auto known = ofAreas.find(area->id);
            if (known == ofAreas.end()) {
                continue;
            }
            Votes& votes = known->second;
            const planar::Area& inside = contacts().boundary(*area);
            for (const auto& [run, net] : decided) {
                const bool lies = std::ranges::any_of(run, [&](const QUuid& id) {
                    const Track* track = contacts().track(id);
                    const Via* via = contacts().via(id);
                    return contacts().net(id) == area->net &&
                           (track ? track->layer == area->layer && (inside.contains(track->from) || inside.contains(track->to)) : inside.contains(via->at));
                });
                if (lies) {
                    votes.pads[net];
                }
            }
            const bool isAlive = held.contains(area->net);
            const Verdict verdict = isAlive && votes.pads.contains(area->net) ? Verdict{Verdict::Is::Own, area->net}
                                                                              : verdictOn(votes, area->net, isAlive, heirsOf(area->net));
            unclear.remove(area->id);
            if (isKept(verdict)) {
                unclear.insert(area->id);
                result.unclear.push_back({Piece::Kind::Area, area->id});
            } else if (verdict.is == Verdict::Is::Goes) {
                layout.areas.edit(area->id, [&](CopperArea& a) { a.net = verdict.to; });
                filled.insert(area->id, verdict.to);
            }
        }
        for (const std::vector<QUuid>& run : open) {
            const QUuid own = contacts().net(run.front());
            give(run, verdictOn(votesOf(run, now, false, filled), own, held.contains(own), heirsOf(own)));
        }
        layout.unclear.assign(unclear.begin(), unclear.end());
        std::ranges::sort(layout.unclear);
    }

    // Tracks end where the pads of the old footprint were: from there a piece is added to where the pad is now.
    void leadToPads(Result& result, const QSet<QUuid>& reshaped, const QSet<QUuid>& gone) {
        if (reshaped.isEmpty()) {
            return;
        }
        Layout& layout = result.design.layout;
        const Parts now(result.design);
        const auto on = [](const Pad& pad, Layer layer) { return pad.hole || (layer.inner == 0 && pad.bottom == layer.bottom); };
        std::vector<std::pair<Track, QUuid>> added; // and the one it goes on from
        QList<QUuid> order(reshaped.begin(), reshaped.end());
        std::ranges::sort(order);
        for (const QUuid& id : std::as_const(order)) {
            const Placement &was = *design.layout.placements.find(id), &is = *layout.placements.find(id);
            const std::vector<PlacedPad> old = parts.pads(was), fresh = now.pads(is);
            for (const Piece& copper : contacts().of(id)) {
                const Track* track = copper.kind == Piece::Kind::Track ? layout.tracks.find(copper.id) : nullptr;
                if (!track || gone.contains(copper.id)) {
                    continue;
                }
                const QUuid net = contacts().net(copper.id);
                const auto meets = [&](const PlacedPad& pad) {
                    return on(pad.pad, track->layer) && planar::distance(copperOf(*track), copperOf(pad.pad)).nm <= 0.0;
                };
                for (const PlacedPad& from : old) {
                    // A track that ends in the middle of a pad, as most do, is on it whatever its size is now.
                    const auto isMiddle = [&](const PlacedPad& pad) {
                        return pad.pad.number == from.pad.number && on(pad.pad, track->layer) && (pad.pad.at == track->from || pad.pad.at == track->to);
                    };
                    if (netOf({Piece::Kind::Pad, id, from.index}) != net || std::ranges::any_of(fresh, isMiddle) || !meets(from)) {
                        continue;
                    }
                    std::vector<const PlacedPad*> to; // some parts have several pads with one number
                    for (const PlacedPad& pad : fresh) {
                        if (!from.pad.number.isEmpty() && pad.pad.number == from.pad.number && on(pad.pad, track->layer)) {
                            to.push_back(&pad);
                        }
                    }
                    if (to.empty() || std::ranges::any_of(to, [&](const PlacedPad* pad) { return meets(*pad); })) {
                        continue;
                    }
                    const auto isFrom = [&](Point end) { return planar::distance(planar::Circle{end, track->width / 2}, copperOf(from.pad)).nm <= 0.0; };
                    const auto far = [](Point a, Point b) {
                        const double x = static_cast<double>(a.x - b.x), y = static_cast<double>(a.y - b.y);
                        return x * x + y * y;
                    };
                    const Point end = isFrom(track->from) ? track->from : isFrom(track->to) ? track->to : from.pad.at;
                    const PlacedPad* next = *std::ranges::min_element(to, {}, [&](const PlacedPad* pad) { return far(pad->pad.at, end); });
                    const auto same = std::ranges::find_if(added, [&](const auto& other) { // several tracks may begin at one pad
                        return other.first.from == end && other.first.to == next->pad.at && other.first.layer == track->layer;
                    });
                    if (same != added.end()) {
                        same->first.width = std::max(same->first.width, track->width);
                        continue;
                    }
                    // The same id each time: what is shown first is what is done then.
                    QUuid piece = QUuid::createUuidV5(id, (copper.id.toString() + from.pad.number).toUtf8());
                    while (layout.tracks.contains(piece)) { // from an update before
                        piece = QUuid::createUuidV5(piece, from.pad.number.toUtf8());
                    }
                    added.push_back({Track{.id = piece, .net = track->net, .layer = track->layer, .width = track->width, .from = end, .to = next->pad.at}, copper.id});
                }
            }
        }
        if (added.empty()) {
            return;
        }
        Check check;
        check.follow(result.design);
        for (const auto& [track, from] : added) {
            const std::vector<Breach> wrong = check.of(track);
            const bool isFree = std::ranges::none_of(wrong, [](const Breach& breach) {
                using K = Piece::Kind;
                return breach.other && (breach.other->kind == K::Pad || breach.other->kind == K::Track || breach.other->kind == K::Via || breach.other->kind == K::KeepOut);
            });
            if (isFree) {
                layout.tracks.put(track);
                check.follow(result.design); // the next one keeps away from it
            } else {
                result.notReached.push_back({Piece::Kind::Track, from});
            }
        }
    }
};

LayoutUpdate::LayoutUpdate(const Design& design, const Check* check) : m(std::make_unique<State>()) {
    m->design = design;
    m->check = check;
    takeNew(m->design); // of one that comes straight from a file
    m->parts = Parts(m->design);
    m->compare();
}
LayoutUpdate::~LayoutUpdate() = default;
LayoutUpdate::LayoutUpdate(LayoutUpdate&&) noexcept = default;
LayoutUpdate& LayoutUpdate::operator=(LayoutUpdate&&) noexcept = default;

const LayoutComparison& LayoutUpdate::comparison() const { return m->found; }
LayoutUpdate::Result LayoutUpdate::apply(const Wish& wish) const { return m->apply(wish); }

LayoutComparison compareWithCircuit(const Design& design, const Check* check) { return LayoutUpdate(design, check).comparison(); }

} // namespace bl::board
