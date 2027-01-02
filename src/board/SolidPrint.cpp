#include "board/SolidPrint.h"

#include "board/Filling.h"

#include <cmath>
#include <numbers>

namespace bl::board {
namespace {

constexpr double kPi = std::numbers::pi;

planar::Ring& addArc(planar::Ring& ring, Point centre, double radius, double from, double sweep) { // both ends with it
    const double tolerance = 4'000.0; // nm, between the arc and its chords
    const double step = radius > tolerance ? 2.0 * std::acos(1.0 - tolerance / radius) : kPi;
    const int count = std::clamp(static_cast<int>(std::ceil(std::abs(sweep) / step)), 2, 90);
    for (int i = 0; i <= count; ++i) {
        const double a = from + sweep * i / count;
        const Point p = centre + Point{std::llround(radius * std::cos(a)), std::llround(radius * std::sin(a))};
        if (ring.empty() || ring.back() != p) {
            ring.push_back(p);
        }
    }
    return ring;
}

// The outline of a shape without inward corners; empty for the others.
planar::Ring convexOf(const Figure& figure) {
    planar::Ring ring;
    if (const auto* s = std::get_if<Stroke>(&figure)) {
        const double angle = std::atan2(static_cast<double>(s->to.y - s->from.y), static_cast<double>(s->to.x - s->from.x));
        const double r = 0.5 * static_cast<double>(s->width);
        addArc(ring, s->to, r, angle - kPi / 2, kPi);
        addArc(ring, s->from, r, angle + kPi / 2, kPi);
    } else if (const auto* box = std::get_if<Rounded>(&figure)) {
        const Length corner = std::clamp<Length>(box->corner, 0, std::min(box->size.x, box->size.y) / 2);
        const Point in{box->size.x / 2 - corner, box->size.y / 2 - corner};
        for (int i = 0; i < 4; ++i) {
            const Point at{i == 0 || i == 3 ? in.x : -in.x, i < 2 ? in.y : -in.y};
            if (corner > 0) {
                addArc(ring, at, static_cast<double>(corner), i * kPi / 2, kPi / 2);
            } else {
                ring.push_back(at);
            }
        }
        for (Point& p : ring) {
            p = box->centre + planar::turned(p, box->angle * 180.0 / kPi);
        }
    }
    return ring;
}

planar::Area areaOf(const Figure& figure) {
    if (const auto* filled = std::get_if<Filled>(&figure)) {
        return planar::Area::clean(filled->rings);
    }
    if (const auto* bend = std::get_if<Bend>(&figure)) {
        const Point way = bend->start - bend->centre;
        const Point end = std::abs(bend->sweep) > 2.0 * kPi - 1e-6 ? bend->start : bend->centre + planar::turned(way, bend->sweep * 180.0 / kPi);
        const double radius = std::hypot(static_cast<double>(way.x), static_cast<double>(way.y)), from = std::atan2(static_cast<double>(way.y), static_cast<double>(way.x));
        if (radius < 1.0) {
            return planar::Area::circle(bend->centre, bend->width / 2);
        }
        // As a row of short tracks: the ends of a whole turn need no care then.
        planar::Ring along;
        addArc(along, bend->centre, radius, from, bend->sweep);
        along.back() = end;
        std::vector<planar::Area> pieces;
        for (std::size_t i = 1; i < along.size(); ++i) {
            pieces.push_back(planar::Area(convexOf(Stroke{along[i - 1], along[i], bend->width})));
        }
        return planar::Area::join(pieces);
    }
    return planar::Area(convexOf(figure));
}

void addBend(const Bend& bend, planar::Triangles& out) { // each piece for itself: they may lie on each other
    const Point way = bend.start - bend.centre;
    planar::Ring along;
    addArc(along, bend.centre, std::hypot(static_cast<double>(way.x), static_cast<double>(way.y)), std::atan2(static_cast<double>(way.y), static_cast<double>(way.x)), bend.sweep);
    for (std::size_t i = 1; i < along.size(); ++i) {
        planar::addConvex(convexOf(Stroke{along[i - 1], along[i], bend.width}), out);
    }
}

Length* widthOf(Figure& figure) { // of a line; null: it is none
    auto *stroke = std::get_if<Stroke>(&figure);
    auto *bend = std::get_if<Bend>(&figure);
    return stroke ? &stroke->width : bend ? &bend->width : nullptr;
}
bool hasNoWidth(Figure figure) {
    const Length* width = std::holds_alternative<Filled>(figure) ? nullptr : widthOf(figure);
    return width && *width <= 0;
}

Point someOf(const Figure& figure) { // a point of it
    return std::visit([](const auto& f) -> Point {
        using T = std::decay_t<decltype(f)>;
        if constexpr (std::is_same_v<T, Stroke>) {
            return f.from;
        } else if constexpr (std::is_same_v<T, Bend>) {
            return f.start;
        } else if constexpr (std::is_same_v<T, Rounded>) {
            return f.centre;
        } else {
            return f.rings.empty() || f.rings.front().empty() ? Point{} : f.rings.front().front();
        }
    }, figure);
}

bool holds(const Bounds& outer, const Bounds& inner) { return outer.contains(inner.low) && outer.contains(inner.high); }

QColor mixed(const QColor& a, const QColor& b, double share) {
    const auto part = [share](int x, int y) { return static_cast<int>(std::lround(x + (y - x) * share)); };
    return {part(a.red(), b.red()), part(a.green(), b.green()), part(a.blue(), b.blue())};
}

} // namespace

planar::Area printArea(const Figure& figure) { return hasNoWidth(figure) ? planar::Area{} : areaOf(figure); }

void addFigure(const Figure& figure, planar::Triangles& out) {
    if (const planar::Ring ring = convexOf(figure); !ring.empty()) {
        planar::addConvex(ring, out);
    } else if (const auto* bend = std::get_if<Bend>(&figure)) {
        addBend(*bend, out);
    } else {
        planar::addTriangles(areaOf(figure), out);
    }
}

QColor coveredCopper(const QColor& mask) {
    return mixed(mask, mask.lightnessF() > 0.7 ? QColor(Qt::black) : QColor(0xff, 0xf0, 0xc0), 0.14);
}

QColor coveredBore(const QColor& mask) { return mixed(mask, Qt::black, 0.35); }

void SolidPrint::take(Made wanted, int key, planar::Triangles& out) {
    if (const auto twice = m_now.find(key); twice != m_now.end()) {
        out.add(twice->second.shape); // the same on both sides
        return;
    }
    auto known = m_known.find(key);
    if (known != m_known.end() && known->second.figure == wanted.figure && known->second.cut == wanted.cut && known->second.within == wanted.within &&
        known->second.inBoard == wanted.inBoard) {
        out.add(known->second.shape);
        m_now.insert(m_known.extract(known));
        return;
    }
    ++m_made;
    if (wanted.cut.empty() && wanted.within.empty() && !wanted.inBoard) {
        addFigure(wanted.figure, wanted.shape);
    } else {
        const auto all = [](const std::vector<Figure>& figures) {
            std::vector<planar::Area> out;
            for (const Figure& figure : figures) {
                out.push_back(areaOf(figure));
            }
            return out;
        };
        planar::Area area = areaOf(wanted.figure);
        if (!wanted.within.empty()) {
            area = area.intersect(planar::Area::join(all(wanted.within)));
        }
        if (wanted.inBoard) {
            area = area.intersect(m_board);
        }
        if (!wanted.cut.empty()) {
            area = area.subtract(all(wanted.cut));
        }
        planar::addTriangles(area, wanted.shape);
    }
    out.add(wanted.shape);
    m_now.insert_or_assign(key, std::move(wanted));
}

std::vector<doc::PrintLayer> SolidPrint::layersOf(const Design& now) {
    m_made = 0;
    m_scene.follow(now);
    for (const CopperArea& area : now.layout.areas) {
        const auto filling = now.fillings.value(area.id); // the scene forgets the copper of an area that went, and it may come back
        m_scene.setCopper(area.id, filling ? filling->copper : planar::Area());
    }
    if (planar::Area board = boardOf(now); board != m_board) {
        m_board = std::move(board);
        std::erase_if(m_known, [](const auto& known) { return known.second.inBoard; });
    }
    if (m_board.empty()) {
        m_known.clear();
        return {};
    }

    const Scene& scene = m_scene.scene();
    enum class What { Other, Copper, Opening, Print, Hole, Covered, Bare };
    struct Item {
        int number = 0;
        What what = What::Other;
        bool bottom = false;
        bool exposed = false; // copper that an opening shows whole
    };
    std::vector<Item> items;
    std::unordered_map<int, std::size_t> copper; // where it is among them
    planar::BoxIndex holes, openings[2], edge;
    for (const int n : scene.meeting(scene.bounds())) {
        const Shape& shape = scene.shape(n);
        Item item{n};
        if (shape.layer == sceneLayer(Extra::Holes)) {
            item.what = m_scene.kindOf(shape.id) != LayoutKind::Via ? What::Hole : now.layout.stack.openVias ? What::Bare : What::Covered;
            if (item.what == What::Hole) {
                holes.put(n, boundsOf(shape.figure));
            }
        } else if (const auto layer = boardLayer(shape.layer); layer && layer->inner == 0) {
            item.bottom = layer->bottom;
            if (layer->kind == LayerKind::Copper && !hasNoWidth(shape.figure)) { // without a width: the line round an area
                item.what = What::Copper;
                copper.emplace(n, items.size());
            } else if (layer->kind == LayerKind::Mask) {
                item.what = What::Opening;
                openings[layer->bottom].put(n, boundsOf(shape.figure));
            } else if (layer->kind == LayerKind::Silkscreen) {
                item.what = What::Print;
            }
        }
        if (item.what != What::Other) {
            items.push_back(item);
        }
    }
    int sides = 0;
    for (const planar::Ring& ring : m_board.rings()) {
        for (std::size_t i = 0; i < ring.size(); ++i) {
            planar::Bounds side;
            side.add(ring[i]), side.add(ring[(i + 1) % ring.size()]);
            edge.put(sides++, side);
        }
    }
    const auto figureOf = [&](const Item& item) {
        Figure figure = scene.shape(item.number).figure;
        if (Length* width = widthOf(figure)) {
            *width = *width > 0 ? *width : kHairline;
        }
        return figure;
    };
    // The figure with what cuts it; nothing: it is not on the board.
    const auto madeOf = [&](const Item& item) -> std::optional<Made> {
        Made made{.figure = figureOf(item)};
        const planar::Bounds box = boundsOf(made.figure);
        made.inBoard = !edge.meeting(box).empty();
        if (!made.inBoard && !m_board.contains(someOf(made.figure))) {
            return std::nullopt;
        }
        for (const int hole : holes.meeting(box)) {
            made.cut.push_back(scene.shape(hole).figure);
        }
        if (item.what == What::Print) {
            for (const int opening : openings[item.bottom].meeting(box)) {
                made.cut.push_back(scene.shape(opening).figure);
            }
        }
        return made;
    };

    const Stack& stack = now.layout.stack;
    const QColor covered = coveredCopper(stack.maskColor), dent = coveredBore(stack.maskColor);
    std::vector<doc::PrintLayer> out;
    const double top = planar::toMm(stack.thickness());
    for (const bool bottom : {false, true}) {
        const bool masked = (bottom ? stack.bottomMask : stack.topMask) > 0;
        const auto layer = [&](doc::PrintLayer::Kind kind, const QColor& color, double above) {
            return doc::PrintLayer{kind, color, bottom ? -above : top + above, bottom, {}};
        };
        using Kind = doc::PrintLayer::Kind;
        doc::PrintLayer under = layer(Kind::Copper, covered, 0.010), dents = layer(Kind::Openings, dent, 0.013), open = layer(Kind::Openings, kLaminate, 0.016);
        doc::PrintLayer bare = layer(Kind::Copper, kFinishedCopper, 0.020), bores = layer(Kind::Openings, kOpenBore, 0.022),
                        print = layer(Kind::Print, stack.printColor, 0.025);
        if (masked) {
            for (const Item& item : items) {
                if (item.what != What::Opening || item.bottom != bottom) {
                    continue;
                }
                std::optional<Made> made = madeOf(item);
                if (!made) {
                    continue;
                }
                const planar::Bounds box = boundsOf(made->figure);
                const QUuid& id = scene.shape(item.number).id;
                std::vector<std::size_t> own, others;
                bool whole = false;
                for (const int n : scene.meeting(box)) {
                    const auto it = copper.find(n);
                    if (it == copper.end() || items[it->second].bottom != bottom) {
                        continue;
                    }
                    const bool ofPart = scene.shape(n).id == id;
                    (ofPart ? own : others).push_back(it->second);
                    if (ofPart && holds(box, boundsOf(scene.shape(n).figure))) {
                        items[it->second].exposed = whole = true;
                    }
                }
                take(*made, item.number, open.shape);
                if (!whole && (!own.empty() || !others.empty())) { // an opening somebody has drawn, or smaller than its pad
                    for (const std::size_t i : own.empty() ? others : own) {
                        made->within.push_back(figureOf(items[i]));
                    }
                    take(std::move(*made), -1 - item.number, bare.shape);
                }
            }
        }
        for (const Item& item : items) {
            if (item.what == What::Opening || item.what == What::Hole || (item.what != What::Covered && item.what != What::Bare && item.bottom != bottom)) {
                continue;
            }
            if (item.what == What::Covered || item.what == What::Bare) { // the plate itself has no holes of vias
                if (std::optional<Made> made = madeOf(item)) {
                    take(std::move(*made), item.number, item.what == What::Bare ? bores.shape : dents.shape);
                }
                continue;
            }
            if (std::optional<Made> made = madeOf(item)) {
                take(std::move(*made), item.number, item.what == What::Print ? print.shape : item.exposed || !masked ? bare.shape : under.shape);
            }
        }
        for (doc::PrintLayer* l : {&under, &dents, &open, &bare, &bores, &print}) {
            if (!l->shape.triangles.empty()) {
                out.push_back(std::move(*l));
            }
        }
    }
    m_known = std::move(m_now);
    m_now.clear();
    return out;
}

} // namespace bl::board
