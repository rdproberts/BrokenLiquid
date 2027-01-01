#include "board/LayoutScene.h"

#include "board/Filling.h"
#include "board/Taken.h"
#include "drawing/Curves.h"

#include <QFont>
#include <QFontMetricsF>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {

constexpr double kDegree = std::numbers::pi / 180.0;

planar::Ring ringOf(const QList<Point>& points) { return {points.begin(), points.end()}; }

// The outlines of a text with its middle at (0, 0), whose capitals are 1000 high. The same texts are drawn over and over.
const std::vector<std::vector<QPointF>>& glyphsOf(const QString& text) {
    static QHash<QString, std::vector<std::vector<QPointF>>> known;
    if (const auto it = known.constFind(text); it != known.constEnd()) {
        return *it;
    }
    if (known.size() > 20'000) {
        known.clear();
    }
    QFont font(QStringLiteral("Arial"));
    font.setPixelSize(256);
    QPainterPath path;
    path.addText(QPointF(), font, text);
    const double scale = 1000.0 / QFontMetricsF(font).capHeight(), middle = path.boundingRect().center().x();
    std::vector<std::vector<QPointF>> rings;
    for (const QPolygonF& polygon : path.toSubpathPolygons()) {
        auto& ring = rings.emplace_back();
        for (qsizetype i = 0; i + 1 < polygon.size(); ++i) { // the last is the first
            ring.emplace_back((polygon[i].x() - middle) * scale, -polygon[i].y() * scale - 500.0);
        }
    }
    return *known.insert(text, std::move(rings));
}

Filled textFigure(const PrintText& text, bool mirrored) {
    Filled out;
    const double size = static_cast<double>(text.height) / 1000.0, c = std::cos(text.angle * kDegree), s = std::sin(text.angle * kDegree);
    for (const auto& glyph : glyphsOf(text.text)) {
        auto& ring = out.rings.emplace_back();
        ring.reserve(glyph.size());
        for (const QPointF& p : glyph) {
            const double x = (mirrored ? -p.x() : p.x()) * size, y = p.y() * size;
            ring.push_back(text.at + Point{std::llround(c * x - s * y), std::llround(s * x + c * y)});
        }
    }
    return out;
}

// Copper, or with `growth` an opening round it. The hole is drawn over it.
std::optional<Figure> figureOf(const Pad& pad, Length growth = 0) {
    const Point size = pad.size + Point{2 * growth, 2 * growth};
    if (pad.shape != PadShape::Polygon && (size.x <= 0 || size.y <= 0)) {
        return std::nullopt;
    }
    switch (pad.shape) {
    case PadShape::Circle: return Stroke{pad.at, pad.at, size.x};
    case PadShape::Obround: {
        const Length width = std::min(size.x, size.y), half = (std::max(size.x, size.y) - width) / 2;
        const Point end = planar::turned(size.x > size.y ? Point{half, 0} : Point{0, half}, pad.angle);
        return Stroke{pad.at - end, pad.at + end, width};
    }
    case PadShape::Rectangle: return Rounded{pad.at, size, std::max<Length>(0, growth), pad.angle * kDegree};
    case PadShape::Rounded: return Rounded{pad.at, size, std::max<Length>(0, pad.corner + growth), pad.angle * kDegree};
    case PadShape::Polygon: break;
    }
    Pad whole = pad;
    whole.hole.reset();
    const planar::Area area = growth == 0 ? copperOf(whole) : copperOf(whole).offset(growth);
    return area.empty() ? std::nullopt : std::optional<Figure>(Filled{area.rings()});
}

Stroke holeFigure(const Pad& pad) {
    const Hole& hole = *pad.hole;
    const Length width = std::min(hole.width, hole.height), half = (std::max(hole.width, hole.height) - width) / 2;
    const Point end = planar::turned(hole.width > hole.height ? Point{half, 0} : Point{0, half}, pad.angle);
    return {pad.at - end, pad.at + end, width};
}

std::optional<Figure> figureOf(const Print& print) {
    if (const auto* line = std::get_if<PrintLine>(&print.shape)) {
        return Stroke{line->from, line->to, line->width};
    }
    if (const auto* arc = std::get_if<PrintArc>(&print.shape)) {
        return Bend{arc->centre, arc->centre + planar::turned({arc->radius, 0}, arc->from), arc->sweep * kDegree, arc->width};
    }
    if (const auto* area = std::get_if<PrintArea>(&print.shape)) {
        return area->outline.size() < 3 ? std::nullopt : std::optional<Figure>(Filled{areaOf(print).rings()});
    }
    const auto& text = std::get<PrintText>(print.shape);
    Filled figure = text.font.isEmpty() ? textFigure(text, print.layer.bottom) : Filled{areaOf(print).rings()};
    return figure.rings.empty() ? std::nullopt : std::optional<Figure>(std::move(figure));
}

Figure figureOf(const Track& track) {
    if (const auto arc = bendOf(track)) {
        return Bend{arc->centre, track.from, arc->sweep, track.width};
    }
    return Stroke{track.from, track.to, track.width};
}

void addHatch(const std::vector<planar::Ring>& rings, double spacing, const std::function<void(Figure)>& add) {
    std::vector<std::vector<drawing::P2>> loops;
    for (const planar::Ring& ring : rings) {
        auto& loop = loops.emplace_back();
        for (const Point p : ring) {
            loop.push_back({planar::toMm(p.x), planar::toMm(p.y)});
        }
    }
    for (const drawing::Curve2& c : drawing::hatch(loops, std::numbers::pi / 4, spacing)) {
        add(Stroke{{planar::fromMm(c.a.x), planar::fromMm(c.a.y)}, {planar::fromMm(c.b.x), planar::fromMm(c.b.y)}, 0});
    }
}

// The same for sides of which some are arcs.
void addContour(const Contour& contour, const std::function<void(Figure)>& add) {
    for (int i = 0, count = static_cast<int>(contour.size()); i < count; ++i) {
        const auto over = contour.bends.constFind(i);
        add(figureOf(Track{.width = 0, .from = contour[i], .to = contour[(i + 1) % count],
                           .over = over == contour.bends.cend() ? std::nullopt : std::optional(*over)}));
    }
}

void addRing(std::span<const Point> ring, const std::function<void(Figure)>& add) { // as thin lines
    for (std::size_t i = 0; i < ring.size(); ++i) {
        add(Stroke{ring[i], ring[(i + 1) % ring.size()], 0});
    }
}

Figure figureOf(const FormLine& line) {
    if (!line.centre) {
        return Stroke{line.from, line.to, 0};
    }
    // The whole turn, or the way from one end to the other.
    const Point a = line.from - *line.centre, b = line.to - *line.centre;
    double sweep = std::atan2(static_cast<double>(b.y), static_cast<double>(b.x)) - std::atan2(static_cast<double>(a.y), static_cast<double>(a.x));
    if (line.clockwise) {
        sweep = sweep >= 0.0 ? sweep - 2.0 * std::numbers::pi : sweep;
    } else {
        sweep = sweep <= 0.0 ? sweep + 2.0 * std::numbers::pi : sweep;
    }
    return Bend{*line.centre, line.from, sweep, 0};
}

double lengthOf(Point way) { return std::hypot(static_cast<double>(way.x), static_cast<double>(way.y)); }

} // namespace

bool LayoutFilter::allows(LayoutKind kind) const {
    switch (kind) {
    case LayoutKind::Track: return tracks;
    case LayoutKind::Via: return vias;
    case LayoutKind::Part: return parts;
    case LayoutKind::Area:
    case LayoutKind::KeepOut: return areas;
    case LayoutKind::Drawing: return texts;
    case LayoutKind::Outline:
    case LayoutKind::Hole: return board;
    }
    return false;
}

std::optional<LayoutKind> LayoutScene::kindOf(const QUuid& id) const {
    const auto it = m_numbers.constFind(id);
    return it == m_numbers.constEnd() ? std::nullopt : std::optional(m_tags[static_cast<std::size_t>(it->front())].kind);
}

// --- filling it ----------------------------------------------------------------------------------------

std::vector<LayoutScene::Tagged> LayoutScene::shapesOf(LayoutKind kind, const QUuid& id) const {
    const Layout& layout = design().layout;
    const QList<Layer> copper = copperLayers(layout.stack);
    std::vector<Tagged> out;
    const auto add = [&](int layer, Figure figure, const QUuid& net = {}, int pad = -1) {
        out.push_back({Shape{id, net, layer, std::move(figure)}, Tag{kind, pad}});
    };
    const auto addPrint = [&](const Print& print) {
        if (auto figure = figureOf(print)) {
            add(sceneLayer(print.layer), std::move(*figure));
        }
    };
    switch (kind) {
    case LayoutKind::Track:
        if (const Track* t = layout.tracks.find(id)) {
            add(sceneLayer(t->layer), figureOf(*t), t->net);
        }
        break;
    case LayoutKind::Via:
        if (const Via* v = layout.vias.find(id)) {
            for (const Layer layer : copper) {
                add(sceneLayer(layer), Stroke{v->at, v->at, v->size}, v->net);
            }
            add(sceneLayer(Extra::Holes), Stroke{v->at, v->at, v->hole}, v->net);
        }
        break;
    case LayoutKind::Part:
        if (const Placement* p = layout.placements.find(id)) {
            for (const PlacedPad& placed : m_parts.pads(*p)) {
                const Pad& pad = placed.pad;
                if (const auto figure = figureOf(pad)) {
                    if (pad.hole) {
                        for (const Layer layer : copper) {
                            add(sceneLayer(layer), *figure, placed.net, placed.index);
                        }
                    } else {
                        add(sceneLayer(Layer{LayerKind::Copper, pad.bottom}), *figure, placed.net, placed.index);
                    }
                }
                for (const bool bottom : {false, true}) {
                    if (pad.hasMask && (pad.hole || pad.bottom == bottom)) {
                        if (auto figure = figureOf(pad, pad.mask.value_or(kMaskGrowth))) {
                            add(sceneLayer(Layer{LayerKind::Mask, bottom}), std::move(*figure), {}, placed.index);
                        }
                    }
                }
                if (pad.hole) {
                    add(sceneLayer(Extra::Holes), holeFigure(pad), placed.net, placed.index);
                } else if (pad.hasPaste) {
                    if (auto figure = figureOf(pad, pad.paste.value_or(0))) {
                        add(sceneLayer(Layer{LayerKind::Paste, pad.bottom}), std::move(*figure), {}, placed.index);
                    }
                }
            }
            for (const Print& print : m_parts.prints(*p)) {
                addPrint(print);
            }
            addRing(m_parts.courtyard(*p), [&](Figure f) { add(sceneLayer(Layer{LayerKind::Courtyard, p->place.bottom}), std::move(f)); });
        }
        break;
    case LayoutKind::Area:
        if (const CopperArea* a = layout.areas.find(id)) {
            const planar::Area filled = m_copper.value(id);
            if (!filled.empty()) {
                add(sceneLayer(a->layer), Filled{filled.rings()}, a->net);
            }
            std::vector<planar::Ring> rings;
            const auto side = [&](Figure f) { add(sceneLayer(a->layer), std::move(f), a->net); };
            if (a->fromEdge) {
                rings = boundaryOf(*a, boardOf(design())).rings();
                for (const planar::Ring& ring : rings) {
                    addRing(ring, side);
                }
            } else {
                for (const Contour& contour : QList<Contour>{a->outline} + a->cuts) {
                    addContour(contour, side);
                    rings.push_back(along(contour));
                }
            }
            if (filled.empty() && !rings.empty()) {
                Bounds box;
                for (const Point p : rings.front()) {
                    box.add(p);
                }
                addHatch(rings, std::clamp(planar::toMm(std::min(box.high.x - box.low.x, box.high.y - box.low.y)) / 25.0, 1.0, 5.0), side);
            }
        }
        break;
    case LayoutKind::Drawing:
        if (const Drawing* d = layout.drawings.find(id)) {
            if (d->negative) {
                // Show where the fill is kept out, so even an unfilled mark can be moved.
                const auto area = areaOf(d->print);
                for (const auto& ring : area.rings()) {
                    addRing(ring, [&](Figure f) { add(sceneLayer(Extra::KeepOuts), std::move(f)); });
                }
                break;
            }
            addPrint(d->print);
            if (d->freeRing) {
                auto dot = std::get<PrintLine>(d->print.shape);
                dot.width += 2 * d->freeRing;
                addPrint({{LayerKind::Mask, d->print.layer.bottom}, dot});
            }
        }
        break;
    case LayoutKind::KeepOut:
        if (const KeepOut* k = layout.keepOuts.find(id)) {
            // Ring by ring: `outline` also has the way from one to the next (see oneOutline()).
            const planar::Ring all = ringOf(k->outline);
            const planar::Area area = all.size() > 2 ? planar::Area(all) : planar::Area();
            const auto line = [&](Figure f) { add(sceneLayer(Extra::KeepOuts), std::move(f)); };
            for (const planar::Ring& ring : area.rings()) {
                addRing(ring, line);
            }
            if (!area.empty()) {
                const Bounds box = area.bounds();
                addHatch(area.rings(), std::max(1.0, planar::toMm(std::max(box.high.x - box.low.x, box.high.y - box.low.y)) / 100.0), line);
            }
        }
        break;
    case LayoutKind::Outline: // in thin lines, whether it closes or not; its holes have ids of their own
        if (const auto shape = design().form.shape; shape && shape->sketch == id) {
            for (const FormLoop& loop : shape->loops) {
                if (loop.kind != FormLoop::Kind::Hole) {
                    for (const FormLine& line : loop.lines) {
                        add(sceneLayer(Layer{LayerKind::Outline}), figureOf(line));
                    }
                }
            }
            for (const FormLine& line : shape->loose) {
                add(sceneLayer(Layer{LayerKind::Outline}), figureOf(line));
            }
        }
        break;
    case LayoutKind::Hole:
        if (const auto shape = design().form.shape) {
            if (const BoardHole* hole = shape->hole(id)) {
                add(sceneLayer(Extra::Holes), Stroke{hole->from, hole->to, hole->size});
                const auto rim = [&](Length grown) {
                    const Length half = hole->size / 2 + grown;
                    if (!hole->isSlot()) {
                        add(sceneLayer(Layer{LayerKind::Outline}), Bend{hole->from, hole->from + Point{half, 0}, 2.0 * std::numbers::pi, 0});
                        return;
                    }
                    const Point way = hole->to - hole->from;
                    const double scale = static_cast<double>(half) / lengthOf(way);
                    const Point side{std::llround(-static_cast<double>(way.y) * scale), std::llround(static_cast<double>(way.x) * scale)};
                    add(sceneLayer(Layer{LayerKind::Outline}), Bend{hole->from, hole->from + side, std::numbers::pi, 0});
                    add(sceneLayer(Layer{LayerKind::Outline}), Bend{hole->to, hole->to - side, std::numbers::pi, 0});
                    add(sceneLayer(Layer{LayerKind::Outline}), Stroke{hole->from + side, hole->to + side, 0});
                    add(sceneLayer(Layer{LayerKind::Outline}), Stroke{hole->from - side, hole->to - side, 0});
                };
                rim(0);
                if (hole->plated) { // a second line for the copper in it
                    rim(-std::min<Length>(150'000, hole->size / 6));
                }
            }
        }
        break;
    }
    return out;
}

std::size_t LayoutScene::put(std::vector<int>& numbers, std::vector<Tagged> shapes) {
    const std::size_t count = std::max(numbers.size(), shapes.size());
    while (numbers.size() > shapes.size()) {
        m_scene.remove(numbers.back());
        numbers.pop_back();
    }
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        auto& [shape, tag] = shapes[i];
        if (i < numbers.size()) {
            m_scene.replace(numbers[i], std::move(shape));
        } else {
            numbers.push_back(m_scene.add(std::move(shape)));
        }
        const auto number = static_cast<std::size_t>(numbers[i]);
        if (number >= m_tags.size()) {
            m_tags.resize(number + 1);
        }
        m_tags[number] = tag;
    }
    return count;
}

std::size_t LayoutScene::put(LayoutKind kind, const QUuid& id) {
    std::vector<int> numbers = m_numbers.take(id);
    for (const int n : numbers) {
        m_centres.remove(n);
    }
    const std::size_t count = put(numbers, shapesOf(kind, id));
    for (const int n : numbers) {
        if (const auto* bend = std::get_if<Bend>(&m_scene.shape(n).figure)) {
            m_centres.put(n, {bend->centre, bend->centre});
        }
    }
    if (!numbers.empty()) {
        m_numbers.insert(id, std::move(numbers));
    }
    return count;
}

std::size_t LayoutScene::putBase() {
    std::vector<Tagged> shapes;
    if (const auto shape = design().form.shape; shape && !shape->board.empty()) {
        shapes.push_back({Shape{{}, {}, sceneLayer(Extra::Base), Filled{shape->board.rings()}}, {}});
    }
    return put(m_base, std::move(shapes));
}

std::size_t LayoutScene::follow(const Design& now) {
    LayoutChange change;
    const Layout& next = now.layout;
    if (m_empty) {
        const auto all = [](const auto& map, std::vector<QUuid>& ids) {
            for (const auto& thing : map) {
                ids.push_back(thing.id);
            }
        };
        all(next.placements, change.placements), all(next.tracks, change.tracks), all(next.vias, change.vias);
        all(next.areas, change.areas), all(next.drawings, change.drawings), all(next.keepOuts, change.keepOuts);
    } else {
        change = changesBetween(design(), now);
        if (change.stack) { // vias and pads with holes are on every layer of copper
            for (const Via& v : next.vias) {
                change.vias.push_back(v.id);
            }
            for (const Placement& p : next.placements) {
                change.placements.push_back(p.id);
            }
            for (auto* ids : {&change.vias, &change.placements}) {
                std::ranges::sort(*ids);
                ids->erase(std::ranges::unique(*ids).begin(), ids->end());
            }
        }
    }
    QSet<QUuid> outlines, holes; // before and now
    if (m_empty || change.form) {
        for (const auto& shape : {design().form.shape, now.form.shape}) {
            if (shape) {
                outlines.insert(shape->sketch);
                for (const BoardHole& hole : shape->holes) {
                    holes.insert(hole.id);
                }
            }
        }
    }
    for (const CopperArea& area : next.areas) { // some go along with the edge
        if (change.form && area.fromEdge) change.areas.push_back(area.id);
    }
    std::ranges::sort(change.areas);
    change.areas.erase(std::ranges::unique(change.areas).begin(), change.areas.end());
    for (const QUuid& id : change.areas) { // the copper stays until there is newer one, if it can stand for the area at all
        const CopperArea *was = design().layout.areas.find(id), *is = next.areas.find(id);
        if (!was || !is || was->layer != is->layer || was->net != is->net) {
            m_copper.remove(id);
        }
    }
    m_parts.follow(now);
    m_empty = false;
    std::size_t count = outlines.isEmpty() ? 0 : putBase();
    for (const QUuid& id : outlines) {
        count += put(LayoutKind::Outline, id);
    }
    for (const QUuid& id : holes) {
        count += put(LayoutKind::Hole, id);
    }
    const auto each = [&](LayoutKind kind, const std::vector<QUuid>& ids) {
        for (const QUuid& id : ids) {
            count += put(kind, id);
        }
    };
    each(LayoutKind::Track, change.tracks), each(LayoutKind::Via, change.vias), each(LayoutKind::Part, change.placements);
    each(LayoutKind::Area, change.areas), each(LayoutKind::Drawing, change.drawings), each(LayoutKind::KeepOut, change.keepOuts);
    return count;
}

std::size_t LayoutScene::setOpen(const std::vector<OpenLine>& lines) {
    std::size_t count = 0;
    QSet<QUuid> left(m_open.keyBegin(), m_open.keyEnd());
    const auto set = [&](const QUuid& net, std::vector<OpenLine> now) {
        auto& [before, numbers] = m_open[net];
        if (before == now) {
            return;
        }
        std::vector<Tagged> shapes;
        for (const OpenLine& line : now) {
            shapes.push_back({Shape{{}, net, sceneLayer(Extra::OpenLines), Stroke{line.from, line.to, 0}}, {}});
        }
        count += put(numbers, std::move(shapes));
        before = std::move(now);
    };
    for (auto it = lines.begin(); it != lines.end();) {
        const auto end = std::find_if(it, lines.end(), [&](const OpenLine& l) { return l.net != it->net; });
        left.remove(it->net);
        set(it->net, {it, end});
        it = end;
    }
    for (const QUuid& net : left) {
        set(net, {});
        m_open.remove(net);
    }
    return count;
}

std::size_t LayoutScene::setCopper(const QUuid& area, const planar::Area& copper) {
    if (!design().layout.areas.contains(area) || m_copper.value(area) == copper) {
        return 0;
    }
    m_copper.insert(area, copper);
    return put(LayoutKind::Area, area);
}

// --- finding things ------------------------------------------------------------------------------------

QUuid LayoutScene::netAt(const QUuid& id, Point at, Length reach, const Look& look) const {
    for (const int n : m_scene.at(at, reach, look.frontToBack())) {
        if (const Shape& shape = m_scene.shape(n); shape.id == id && !shape.group.isNull()) {
            return shape.group;
        }
    }
    return {};
}

// --- names ---------------------------------------------------------------------------------------------

std::vector<CopperName> LayoutScene::names(const Bounds& seen, const Look& look, double pixelsPerMm, double smallest) const {
    const Length least = planar::fromMm(smallest / pixelsPerMm);
    const std::vector<int> order = look.frontToBack();
    const QHash<QUuid, QString> known = netNames(design());
    std::vector<CopperName> out;
    // A line of text takes about 0.75 of its height for each letter, and stands off from the edge.
    const auto fits = [](const QString& text, Length height, double room) { return 0.75 * static_cast<double>(height) * static_cast<double>(text.size() + 1) <= room; };
    const auto upright = [&](double degrees) { // never upside down, from either side
        double turn = std::remainder(look.fromBelow ? 180.0 - degrees : degrees, 180.0);
        turn = turn <= -90.0 + 1e-9 ? turn + 180.0 : turn;
        return turn;
    };
    for (const int n : m_scene.meeting(seen)) {
        const Shape& shape = m_scene.shape(n);
        const auto layer = boardLayer(shape.layer);
        if (!layer || layer->kind != LayerKind::Copper || std::ranges::find(order, shape.layer) == order.end() || (look.active && shape.layer != *look.active)) {
            continue;
        }
        const Tag& tag = m_tags[static_cast<std::size_t>(n)];
        const QString net = known.value(shape.group);
        if (tag.kind == LayoutKind::Track) {
            const auto* line = std::get_if<Stroke>(&shape.figure);
            const Length height = line ? line->width * 6 / 10 : 0;
            if (height < least || net.isEmpty()) {
                continue;
            }
            // On the part of it that can be seen.
            const Point way = line->to - line->from;
            const double length = lengthOf(way);
            double from = 0.0, to = 1.0;
            const auto clip = [&](double start, double step, double low, double high) {
                if (step == 0.0) {
                    return;
                }
                const double a = (low - start) / step, b = (high - start) / step;
                from = std::max(from, std::min(a, b)), to = std::min(to, std::max(a, b));
            };
            clip(static_cast<double>(line->from.x), static_cast<double>(way.x), static_cast<double>(seen.low.x), static_cast<double>(seen.high.x));
            clip(static_cast<double>(line->from.y), static_cast<double>(way.y), static_cast<double>(seen.low.y), static_cast<double>(seen.high.y));
            if (to <= from || !fits(net, height, (to - from) * length)) {
                continue;
            }
            const double t = 0.5 * (from + to);
            const Point middle = line->from + Point{std::llround(t * static_cast<double>(way.x)), std::llround(t * static_cast<double>(way.y))};
            out.push_back({net, middle, upright(std::atan2(static_cast<double>(way.y), static_cast<double>(way.x)) / kDegree), height});
        } else if (tag.kind == LayoutKind::Part && tag.pad >= 0) {
            const Placement* placement = design().layout.placements.find(shape.id);
            const Footprint* footprint = placement ? m_parts.footprint(*placement) : nullptr;
            if (!footprint || tag.pad >= footprint->pads.size() || (!look.active && shape.layer != sceneLayer(Layer{LayerKind::Copper, look.fromBelow}) && footprint->pads[tag.pad].hole)) {
                continue; // a pad on all layers is named once
            }
            const Pad pad = placement->place.apply(footprint->pads[tag.pad]);
            if (pad.shape == PadShape::Polygon) {
                continue;
            }
            const Length across = pad.shape == PadShape::Circle ? pad.size.x : pad.size.y;
            const bool tall = across > pad.size.x;
            const Length room = std::max(pad.size.x, across), narrow = std::min(pad.size.x, across);
            const double degrees = upright(pad.angle + (tall ? 90.0 : 0.0));
            const auto line = [&](const QString& text, Length height, double off) {
                if (!text.isEmpty() && height >= least && fits(text, height, static_cast<double>(room))) {
                    // Downwards for the reader.
                    const Point down = planar::turned({0, std::llround(-off)}, look.fromBelow ? -degrees : degrees);
                    out.push_back({text, pad.at + down, degrees, height});
                    return true;
                }
                return false;
            };
            const Length small = narrow * 3 / 10;
            if (pad.hole || net.isEmpty() || small < least || !fits(net, small, static_cast<double>(room))) {
                const Length height = pad.hole ? std::min(pad.hole->width, pad.hole->height) * 6 / 10 : narrow * 5 / 10;
                Length fit = height;
                while (fit >= least && !fits(pad.number, fit, static_cast<double>(room))) {
                    fit = fit * 3 / 4;
                }
                line(pad.number, fit, 0.0);
            } else {
                line(pad.number, small, -0.21 * static_cast<double>(narrow));
                line(net, small, 0.21 * static_cast<double>(narrow));
            }
        }
    }
    return out;
}

// --- snapping ------------------------------------------------------------------------------------------

Snapped LayoutScene::snap(Point at, Length reach, const Look& look, const SnapTo& to) const {
    const std::vector<int> order = look.frontToBack();
    const Bounds box{at - Point{reach, reach}, at + Point{reach, reach}};
    Snapped best{at, SnapKind::Nothing};
    double nearest = static_cast<double>(reach);
    const auto offer = [&](Point p, SnapKind kind) {
        const double away = lengthOf(p - at);
        // Of two at the same place the same one, however the shapes are numbered.
        if (away < nearest || (away == nearest && (best.to == SnapKind::Nothing || std::pair(kind, p) < std::pair(best.to, best.at)))) {
            nearest = away, best = {p, kind};
        }
    };
    const auto visible = [&](int layer) { return std::ranges::find(order, layer) != order.end(); };
    if (to.pads || to.ends || to.centres) {
        for (const int n : m_scene.meeting(box)) {
            const Shape& shape = m_scene.shape(n);
            if (shape.id.isNull() || !visible(shape.layer)) {
                continue;
            }
            const Tag& tag = m_tags[static_cast<std::size_t>(n)];
            const auto* line = std::get_if<Stroke>(&shape.figure);
            const auto* bend = std::get_if<Bend>(&shape.figure);
            if (tag.kind == LayoutKind::Part && tag.pad >= 0) {
                if (to.pads) {
                    if (const auto* box2 = std::get_if<Rounded>(&shape.figure)) {
                        offer(box2->centre, SnapKind::Pad);
                    } else if (line) {
                        offer({(line->from.x + line->to.x) / 2, (line->from.y + line->to.y) / 2}, SnapKind::Pad);
                    }
                }
            } else if (tag.kind == LayoutKind::Via) {
                if (to.centres) {
                    offer(line->from, SnapKind::Centre);
                }
            } else if (to.ends && line) {
                const bool hatched = (tag.kind == LayoutKind::Area || tag.kind == LayoutKind::KeepOut);
                if (!hatched || isCorner(shape.id, line->from)) offer(line->from, SnapKind::End);
                if (!hatched || isCorner(shape.id, line->to)) offer(line->to, SnapKind::End);
            } else if (to.ends && bend && std::abs(bend->sweep) < 2.0 * std::numbers::pi - 1e-9) {
                const Point start = bend->start - bend->centre;
                offer(bend->start, SnapKind::End);
                offer(bend->centre + planar::turned(start, bend->sweep / kDegree), SnapKind::End);
            }
        }
        if (to.centres) {
            for (const int n : m_centres.meeting(box)) {
                const Shape& shape = m_scene.shape(n);
                if (visible(shape.layer)) {
                    offer(std::get<Bend>(shape.figure).centre, SnapKind::Centre);
                }
            }
        }
    }
    if (best.to == SnapKind::Nothing && to.grid && to.pitch > 0) {
        const auto round = [&](Length v, Length origin) {
            const Length off = v - origin, half = to.pitch / 2;
            return origin + (off >= 0 ? (off + half) / to.pitch : -((-off + half) / to.pitch)) * to.pitch;
        };
        best = {{round(at.x, to.origin.x), round(at.y, to.origin.y)}, SnapKind::Grid};
    }
    return best;
}

bool LayoutScene::isCorner(const QUuid& id, Point p) const {
    const Layout& layout = design().layout;
    if (const CopperArea* a = layout.areas.find(id)) {
        return a->outline.contains(p) || std::ranges::any_of(a->cuts, [&](const Contour& cut) { return cut.contains(p); });
    }
    const KeepOut* k = layout.keepOuts.find(id);
    return k && k->outline.contains(p);
}

} // namespace bl::board
