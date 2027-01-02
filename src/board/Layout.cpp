#include "board/Layout.h"

#include "electrical/Json.h"

#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace bl::board {

using planar::Area;
using planar::turned;

// --- layers --------------------------------------------------------------------------------------------

Length Stack::thickness() const {
    Length sum = topMask + bottomMask;
    for (Length t : copper) {
        sum += t;
    }
    for (const Sheet& s : between) {
        sum += s.thickness;
    }
    return sum;
}

Stack stackOf(int copperLayers) {
    constexpr Length kBoard = 1'600'000, kMask = 10'000, kOutside = 35'000, kInside = 17'500, kThin = 200'000;
    const int count = std::clamp(copperLayers, 1, kMostCopper);
    Stack stack;
    stack.topMask = stack.bottomMask = kMask;
    for (int i = 0; i < count; ++i) {
        stack.copper << (i == 0 || i == count - 1 ? kOutside : kInside);
    }
    const Length left = kBoard - stack.thickness();
    const int sheets = std::max(1, count - 1);
    for (int i = 0; i < sheets; ++i) {
        const Length thickness = count == 4 ? (i == 1 ? left - 2 * kThin : kThin) : left / sheets + (i == 0 ? left % sheets : 0);
        stack.between << Sheet{QStringLiteral("FR-4"), thickness};
    }
    return stack;
}

QList<Layer> copperLayers(const Stack& stack) {
    QList<Layer> all;
    const int count = static_cast<int>(stack.copper.size());
    for (int i = 0; i < count; ++i) {
        const bool bottom = count == 1 ? stack.onlyBottom : i == count - 1;
        all << Layer{LayerKind::Copper, bottom, i > 0 && !bottom ? i : 0};
    }
    return all;
}

QList<Layer> allLayers(const Stack& stack) {
    using enum LayerKind;
    constexpr std::array kOutside{Courtyard, Notes, Silkscreen, Paste, Mask}; // from outside in
    QList<Layer> all;
    for (LayerKind kind : kOutside) {
        all << Layer{kind, false};
    }
    all += copperLayers(stack);
    for (auto kind = kOutside.rbegin(); kind != kOutside.rend(); ++kind) {
        all << Layer{*kind, true};
    }
    return all << Layer{Outline};
}

int copperIndex(const Stack& stack, Layer layer) {
    const int count = static_cast<int>(stack.copper.size());
    if (layer.kind != LayerKind::Copper) {
        return -1;
    }
    if (layer.inner > 0) {
        return layer.inner < count - 1 ? layer.inner : -1;
    }
    if (count == 1) {
        return layer.bottom == stack.onlyBottom ? 0 : -1;
    }
    return layer.bottom ? count - 1 : 0;
}

// --- parts ---------------------------------------------------------------------------------------------

double turnOf(double degrees) {
    const double turn = std::fmod(degrees, 360.0);
    return turn < 0.0 ? turn + 360.0 : turn + 0.0; // never -0
}

Point Place::apply(Point p) const { return turned({bottom ? -p.x : p.x, p.y}, angle) + at; }

Pad Place::apply(const Pad& pad) const {
    Pad on = pad;
    on.at = apply(pad.at);
    on.angle = turnOf(bottom ? angle - pad.angle : angle + pad.angle);
    on.bottom = pad.bottom != bottom;
    if (bottom) { // turned and moved with the pad, so only mirrored here
        for (Point& p : on.outline) {
            p.x = -p.x;
        }
    }
    return on;
}

Print Place::apply(const Print& print, int copperLayers) const {
    Print on = print;
    if (bottom) {
        on.layer = flipped(print.layer, copperLayers);
    }
    if (auto* line = std::get_if<PrintLine>(&on.shape)) {
        line->from = apply(line->from);
        line->to = apply(line->to);
    } else if (auto* arc = std::get_if<PrintArc>(&on.shape)) {
        arc->centre = apply(arc->centre);
        arc->from = turnOf(angle + (bottom ? 180.0 - arc->from - arc->sweep : arc->from));
    } else if (auto* area = std::get_if<PrintArea>(&on.shape)) {
        for (Point& p : area->outline) {
            p = apply(p);
        }
    } else {
        auto& text = std::get<PrintText>(on.shape);
        text.at = apply(text.at);
        text.angle = turnOf(bottom ? angle - text.angle : angle + text.angle);
    }
    return on;
}

// --- copper --------------------------------------------------------------------------------------------

namespace {

constexpr double kFlat = 490.0; // nm between an arc and the lines that stand for it

struct Arc {
    double x = 0.0, y = 0.0, radius = 0.0; // the centre as seen from track.from, or the whole numbers would lose digits
    double start = 0.0, sweep = 0.0;       // radians, counter-clockwise
};

// None for a straight track, and for an arc that is as good as straight.
std::optional<Arc> arcOf(const Track& track) {
    if (!track.over) {
        return std::nullopt;
    }
    const Point a = *track.over - track.from, b = track.to - track.from;
    const double ax = static_cast<double>(a.x), ay = static_cast<double>(a.y), bx = static_cast<double>(b.x), by = static_cast<double>(b.y);
    const double cross = static_cast<double>(a.x * b.y - a.y * b.x); // exact until here: at most 8e18
    if (cross == 0.0) {
        return std::nullopt;
    }
    const double aa = ax * ax + ay * ay, bb = bx * bx + by * by;
    Arc arc;
    arc.x = (by * aa - ay * bb) / (2.0 * cross);
    arc.y = (ax * bb - bx * aa) / (2.0 * cross);
    arc.radius = std::hypot(arc.x, arc.y);
    arc.start = std::atan2(-arc.y, -arc.x);
    double end = std::atan2(by - arc.y, bx - arc.x) - arc.start;
    constexpr double kTurn = 2.0 * std::numbers::pi;
    if (cross < 0.0) { // the three points in their order go round clockwise, so the arc does
        while (end >= 0.0) end -= kTurn;
    } else {
        while (end <= 0.0) end += kTurn;
    }
    arc.sweep = end;
    const double turn = std::abs(end);
    if (turn < std::numbers::pi ? arc.radius * (1.0 - std::cos(turn / 2.0)) <= kFlat : arc.radius > static_cast<double>(planar::kLimit)) {
        return std::nullopt; // or it would go round outside every board
    }
    return arc;
}

int stepsOf(const Arc& arc, double radius) {
    const double step = radius <= 2.0 * kFlat ? std::numbers::pi / 3.0 : 2.0 * std::acos(1.0 - kFlat / radius);
    return std::max(1, static_cast<int>(std::ceil(std::abs(arc.sweep) / step)));
}

void go(std::vector<Point>& points, const Track& track, const Arc& arc, double radius, bool back = false) {
    const int steps = stepsOf(arc, radius);
    for (int i = 0; i <= steps; ++i) {
        const double angle = arc.start + arc.sweep * (back ? steps - i : i) / steps;
        points.push_back(track.from + Point{std::llround(arc.x + radius * std::cos(angle)), std::llround(arc.y + radius * std::sin(angle))});
    }
}

} // namespace

std::optional<TrackArc> bendOf(const Track& track) {
    const auto arc = arcOf(track);
    return arc ? std::optional(TrackArc{track.from + Point{std::llround(arc->x), std::llround(arc->y)}, arc->sweep}) : std::nullopt;
}

std::vector<Point> along(const Track& track) {
    std::vector<Point> points;
    if (const auto arc = arcOf(track)) {
        go(points, track, *arc, arc->radius);
        points.front() = track.from; // to the nanometre
        points.back() = track.to;
        return points;
    }
    return {track.from, track.to};
}

bool isOnBoard(const Track& track) {
    return std::ranges::all_of(along(track), [](Point p) { return std::max(std::abs(p.x), std::abs(p.y)) <= kBoardLimit; });
}

Area copperOf(const Track& track) {
    const Length half = track.width / 2;
    if (half <= 0) {
        return {};
    }
    const auto arc = arcOf(track);
    if (!arc) {
        return Area::track(track.from, track.to, half);
    }
    planar::Ring ring;
    go(ring, track, *arc, arc->radius + static_cast<double>(half));
    if (const double inner = arc->radius - static_cast<double>(half); inner > 0.0) {
        go(ring, track, *arc, inner, true);
    } else {
        ring.push_back(track.from + Point{std::llround(arc->x), std::llround(arc->y)});
    }
    return Area::join(std::array{Area(std::move(ring)), Area::circle(track.from, half), Area::circle(track.to, half)});
}

std::vector<Point> along(const Contour& contour) {
    std::vector<Point> points;
    for (int i = 0, count = static_cast<int>(contour.size()); i < count; ++i) {
        const auto over = contour.bends.constFind(i);
        if (over == contour.bends.cend()) {
            points.push_back(contour[i]);
        } else {
            const std::vector<Point> arc = along(Track{.from = contour[i], .to = contour[(i + 1) % count], .over = *over});
            points.insert(points.end(), arc.begin(), arc.end() - 1);
        }
    }
    return points;
}

Area areaOf(const Contour& contour) {
    const planar::Ring ring = along(contour);
    return ring.size() < 3 ? Area() : Area::clean(std::span(&ring, 1));
}

Area copperOf(const Via& via) { return via.size > 1 ? Area::circle(via.at, via.size / 2) : Area(); }

// --- files ---------------------------------------------------------------------------------------------

namespace {

using namespace electrical::files;

constexpr std::array<const char*, 3> kPadJoins{"spokes", "solid", "none"};

json places(const QList<Point>& points) {
    json j = json::array();
    for (const Point& p : points) {
        j.push_back(mm(p));
    }
    return j;
}
QList<Point> outlineFrom(const json& j) {
    QList<Point> points;
    each(j, "outline", [&](const json& p) { points << point(p, kBoardLimit); });
    if (points.size() < 3) {
        refuse("an outline has fewer than three corners");
    }
    return points;
}
json contourJson(const Contour& contour) {
    json j = places(contour);
    for (const auto& [corner, over] : contour.bends.asKeyValueRange()) {
        j[static_cast<std::size_t>(corner)] = {{"at", mm(contour[corner])}, {"over", mm(over)}}; // on the way to the next one
    }
    return j;
}
Contour contourFrom(const json& j) {
    Contour contour;
    if (!j.is_array()) {
        refuse("an outline is no list of corners");
    }
    for (const json& corner : j) {
        if (corner.is_object()) {
            contour.bends.insert(static_cast<int>(contour.size()), point(need(corner, "over"), kBoardLimit));
            contour << point(need(corner, "at"), kBoardLimit);
        } else {
            contour << point(corner, kBoardLimit);
        }
    }
    if (contour.size() < (contour.bends.isEmpty() ? 3 : 2)) {
        refuse("an outline has fewer than three corners");
    }
    const std::vector<Point> way = along(contour);
    if (std::ranges::any_of(way, [](Point p) { return std::max(std::abs(p.x), std::abs(p.y)) > kBoardLimit; })) {
        refuse("an arc goes too far out");
    }
    return contour;
}
PadJoin joinFrom(const json& j, const char* key, PadJoin otherwise) {
    const auto word = value<std::string>(j, key, kPadJoins[static_cast<std::size_t>(otherwise)]);
    const auto join = std::ranges::find(kPadJoins, word);
    if (join == kPadJoins.end()) {
        refuse("\"" + word + "\" is no way to join pads");
    }
    return static_cast<PadJoin>(join - kPadJoins.begin());
}
Point placeFrom(const json& j, const char* key) { return point(need(j, key), kBoardLimit); }
Length sizeFrom(const json& j, const char* key, Length least = 1) {
    const Length size = length(need(j, key), kBoardLimit);
    if (size < least) {
        refuse(std::string("\"") + key + "\" is too small");
    }
    return size;
}
double angleFrom(const json& j, const char* key) {
    const double angle = value(j, key, 0.0);
    if (!std::isfinite(angle)) {
        refuse(std::string("\"") + key + "\" is no angle");
    }
    return turnOf(angle);
}
Layer layerFrom(const json& j) {
    const auto word = j.is_string() ? j.get<std::string>() : std::string();
    const auto on = layer(word);
    if (!on) {
        refuse("\"" + word + "\" is no layer");
    }
    return *on;
}
Layer copperFrom(const json& j) {
    const Layer on = layerFrom(j);
    if (on.kind != LayerKind::Copper) {
        refuse("copper is on a layer that has none");
    }
    return on;
}
QUuid netFrom(const json& j) { return j.contains("net") ? id(j, "net") : QUuid(); }

json owned(const QUuid& id, const QUuid& net, bool locked) {
    json o{{"id", text(id)}};
    if (!net.isNull()) {
        o["net"] = text(net);
    }
    if (locked) {
        o["locked"] = true;
    }
    return o;
}

json stackJson(const Stack& stack) {
    json o{{"copper", json::array()}, {"between", json::array()}, {"topMask", mm(stack.topMask)}, {"bottomMask", mm(stack.bottomMask)}};
    for (Length t : stack.copper) {
        o["copper"].push_back(mm(t));
    }
    for (const Sheet& s : stack.between) {
        o["between"].push_back({{"material", text(s.material)}, {"thickness", mm(s.thickness)}});
    }
    if (stack.onlyBottom) {
        o["onlyBottom"] = true;
    }
    if (stack.openVias) {
        o["openVias"] = true;
    }
    const Stack usual;
    for (const auto& [key, color] : {std::pair("maskColor", &Stack::maskColor), {"printColor", &Stack::printColor}}) {
        if (stack.*color != usual.*color) {
            o[key] = text((stack.*color).name());
        }
    }
    return o;
}
Stack stackFrom(const json& j) {
    constexpr Length kMost = 100 * planar::kPerMm;
    const auto thickness = [](const json& t, Length least) {
        const Length n = length(t, kMost);
        if (n < least) {
            refuse("a layer has no thickness");
        }
        return n;
    };
    Stack stack;
    each(j, "copper", [&](const json& t) { stack.copper << thickness(t, 1); });
    each(j, "between", [&](const json& s) { stack.between << Sheet{string(s, "material"), thickness(need(s, "thickness"), 1)}; });
    if (stack.copper.isEmpty() || stack.copper.size() > kMostCopper || stack.between.size() != std::max<qsizetype>(1, stack.copper.size() - 1)) {
        refuse("the layers of the board do not go together");
    }
    stack.topMask = thickness(need(j, "topMask"), 0);
    stack.bottomMask = thickness(need(j, "bottomMask"), 0);
    stack.onlyBottom = value(j, "onlyBottom", false);
    stack.openVias = value(j, "openVias", false);
    for (const auto& [key, color] : {std::pair("maskColor", &Stack::maskColor), {"printColor", &Stack::printColor}}) {
        if (j.contains(key)) {
            const QColor given = QColor::fromString(string(j, key));
            if (!given.isValid()) {
                refuse("a colour of the board cannot be read");
            }
            stack.*color = given;
        }
    }
    return stack;
}

// Into the list of that name, in the order of ids: the same layout is the same file, and a change is where it was made.
template <class T, class F> void write(json& j, const char* key, const SharedMap<T>& items, F&& jsonOf) {
    if (items.isEmpty()) {
        return;
    }
    json& list = j[key] = json::array();
    list.get_ref<json::array_t&>().reserve(static_cast<std::size_t>(items.size()));
    for (const T* item : items.sorted()) {
        list.push_back(jsonOf(*item));
    }
}
template <class T, class F> void read(const json& j, const char* key, SharedMap<T>& items, F&& itemFrom) {
    each(j, key, [&](const json& o) {
        T item = itemFrom(o);
        item.id = id(o, "id");
        if constexpr (requires { item.locked; }) {
            item.locked = value(o, "locked", false);
        }
        if (items.contains(item.id)) {
            refuse(std::string("two of \"") + key + "\" have the same id");
        }
        items.put(std::move(item));
    });
}

// Footprints of parts that wait for an update are kept with the layout: the circuit's may be another by now.
using Shapes = std::vector<std::shared_ptr<const Footprint>>;
json takenJson(const TakenPart& part, Shapes& shapes) {
    json o{{"reference", text(part.reference)}, {"value", text(part.value)}, {"footprint", text(part.footprint)}};
    if (part.shape) {
        auto it = std::ranges::find_if(shapes, [&](const auto& shape) { return shape == part.shape || *shape == *part.shape; });
        if (it == shapes.end()) {
            shapes.push_back(part.shape);
            it = shapes.end() - 1;
        }
        o["shape"] = it - shapes.begin();
        o["pads"] = json::array();
        for (const TakenPad& pad : part.pads) {
            json& p = o["pads"].emplace_back(json{{"pin", text(pad.pin)}});
            if (!pad.net.isNull()) {
                p["net"] = text(pad.net);
            }
        }
    }
    return o;
}
TakenPart takenFrom(const json& o, const Shapes& shapes) {
    TakenPart part{string(o, "reference"), string(o, "value"), string(o, "footprint"), {}, {}};
    if (o.contains("shape")) {
        const int shape = value(o, "shape", -1);
        if (shape < 0 || shape >= std::ssize(shapes)) {
            refuse("a part on the board has a footprint that is not there");
        }
        part.shape = shapes[static_cast<std::size_t>(shape)];
        each(o, "pads", [&](const json& p) { part.pads.append({string(p, "pin"), netFrom(p)}); });
        if (part.pads.size() != part.shape->pads.size()) {
            refuse("a part on the board has other pads than its footprint");
        }
    }
    return part;
}

} // namespace

bool TakenPart::operator==(const TakenPart& o) const {
    return reference == o.reference && value == o.value && footprint == o.footprint && pads == o.pads &&
           (shape == o.shape || (shape && o.shape && *shape == *o.shape));
}
bool Placement::operator==(const Placement& o) const {
    return id == o.id && path == o.path && component == o.component && place == o.place && locked == o.locked &&
           referenceText == o.referenceText && valueText == o.valueText &&
           (taken == o.taken || (taken && o.taken && *taken == *o.taken));
}

json toJson(const Layout& layout) {
    json j{{"schema", kLayoutSchema}, {"stack", stackJson(layout.stack)}};
    if (layout.origin != Point{}) {
        j["origin"] = mm(layout.origin);
    }
    Shapes shapes;
    write(j, "placements", layout.placements, [&](const Placement& p) {
        json o = owned(p.id, {}, p.locked);
        for (const QUuid& id : p.path) {
            o["path"].push_back(text(id));
        }
        o["part"] = text(p.component);
        o["at"] = mm(p.place.at);
        if (p.place.angle != 0.0) {
            o["angle"] = p.place.angle;
        }
        if (p.place.bottom) {
            o["bottom"] = true;
        }
        if (p.referenceText) o["referenceText"] = toJson(Print{{LayerKind::Silkscreen}, *p.referenceText});
        if (p.valueText) o["valueText"] = toJson(Print{{LayerKind::Silkscreen}, *p.valueText});
        if (p.taken) {
            o["taken"] = takenJson(*p.taken, shapes);
        }
        return o;
    });
    for (const auto& shape : shapes) {
        j["footprints"].push_back(toJson(*shape));
    }
    write(j, "nets", layout.nets, [](const TakenNet& net) {
        json o{{"id", text(net.id)}, {"name", text(net.name)}};
        if (!net.byHand.isEmpty()) {
            o["class"] = text(net.byHand);
        }
        for (const QUuid& heir : net.heirs) {
            o["heirs"].push_back(text(heir));
        }
        return o;
    });
    for (const QUuid& id : layout.unclear) {
        j["unclear"].push_back(text(id));
    }
    write(j, "tracks", layout.tracks, [](const Track& t) {
        json o = owned(t.id, t.net, t.locked);
        if (t.overrideRule) o["overrideRule"] = true;
        o["layer"] = keyOf(t.layer);
        o["width"] = mm(t.width);
        o["from"] = mm(t.from);
        o["to"] = mm(t.to);
        if (t.over) {
            o["over"] = mm(*t.over);
        }
        return o;
    });
    write(j, "vias", layout.vias, [](const Via& v) {
        json o = owned(v.id, v.net, v.locked);
        if (v.overrideRule) o["overrideRule"] = true;
        o["at"] = mm(v.at);
        o["size"] = mm(v.size);
        o["hole"] = mm(v.hole);
        return o;
    });
    write(j, "areas", layout.areas, [](const CopperArea& a) {
        json o = owned(a.id, a.net, a.locked);
        o["layer"] = keyOf(a.layer);
        if (a.fromEdge) {
            o["fromEdge"] = mm(*a.fromEdge);
        } else {
            o["outline"] = contourJson(a.outline);
        }
        for (const Contour& cut : a.cuts) {
            o["cuts"].push_back(contourJson(cut));
        }
        o["distance"] = mm(a.distance);
        o["narrowest"] = mm(a.narrowest);
        o["pads"] = kPadJoins[static_cast<std::size_t>(a.pads)];
        o["holes"] = kPadJoins[static_cast<std::size_t>(a.holes)];
        o["vias"] = kPadJoins[static_cast<std::size_t>(a.vias)];
        o["spokes"] = {{"count", a.spokes}, {"width", mm(a.spokeWidth)}, {"gap", mm(a.spokeGap)}, {"angle", a.spokeAngle}, {"fewest", a.fewestSpokes}};
        if (a.smallestIsland != 0) {
            o["smallestIsland"] = mm(a.smallestIsland);
        }
        if (a.order != 0) {
            o["order"] = a.order;
        }
        return o;
    });
    write(j, "drawings", layout.drawings, [](const Drawing& d) {
        json o = toJson(d.print);
        if (d.negative) o["negative"] = true;
        if (d.freeRing) o["freeRing"] = mm(d.freeRing);
        o.update(owned(d.id, {}, d.locked));
        return o;
    });
    write(j, "keepOuts", layout.keepOuts, [](const KeepOut& k) {
        json o = owned(k.id, {}, k.locked); // its sketch has the name and the lines
        for (const Layer& l : k.layers) {
            o["layers"].push_back(keyOf(l));
        }
        for (const auto& [key, on] : {std::pair("tracks", k.tracks), std::pair("vias", k.vias), std::pair("areas", k.areas), std::pair("parts", k.parts)}) {
            if (!on) {
                o[key] = false;
            }
        }
        if (k.height != 0) {
            o["height"] = mm(k.height);
        }
        return o;
    });
    return j;
}

Layout layoutFrom(const json& j) {
    if (const int schema = value(j, "schema", 0); schema != kLayoutSchema) {
        refuse(schema > kLayoutSchema ? "its layout was made by a newer BrokenLiquid" : "the \"schema\" of its layout cannot be read");
    }
    Layout layout;
    layout.stack = stackFrom(need(j, "stack"));
    if (j.contains("origin")) {
        layout.origin = placeFrom(j, "origin");
    }
    Shapes shapes;
    each(j, "footprints", [&](const json& o) { shapes.push_back(std::make_shared<const Footprint>(footprintFrom(o))); });
    read(j, "nets", layout.nets, [](const json& o) {
        TakenNet net{.name = string(o, "name"), .byHand = string(o, "class")};
        each(o, "heirs", [&](const json& id) { net.heirs << idFrom(id); });
        return net;
    });
    each(j, "unclear", [&](const json& id) { layout.unclear << idFrom(id); });
    std::ranges::sort(layout.unclear);
    QSet<PinRef> placed; // without a number
    read(j, "placements", layout.placements, [&](const json& o) {
        Placement p;
        each(o, "path", [&](const json& id) { p.path << idFrom(id); });
        p.component = id(o, "part");
        p.place = {placeFrom(o, "at"), angleFrom(o, "angle"), value(o, "bottom", false)};
        if (placed.contains({p.path, p.component, {}})) {
            refuse("a part stands in two places");
        }
        placed.insert({p.path, p.component, {}});
        if (o.contains("referenceText")) p.referenceText = std::get<PrintText>(printFrom(o.at("referenceText"), kBoardLimit).shape);
        if (o.contains("valueText")) p.valueText = std::get<PrintText>(printFrom(o.at("valueText"), kBoardLimit).shape);
        if (o.contains("taken")) {
            p.taken = std::make_shared<const TakenPart>(takenFrom(o.at("taken"), shapes));
        }
        return p;
    });
    read(j, "tracks", layout.tracks, [](const json& o) {
        Track t;
        t.net = netFrom(o);
        t.overrideRule = value(o, "overrideRule", false);
        t.layer = copperFrom(need(o, "layer"));
        t.width = sizeFrom(o, "width", 2);
        t.from = placeFrom(o, "from");
        t.to = placeFrom(o, "to");
        if (o.contains("over")) {
            t.over = placeFrom(o, "over");
            if (!isOnBoard(t)) {
                refuse("an arc goes too far out");
            }
        }
        return t;
    });
    read(j, "vias", layout.vias, [](const json& o) {
        Via v;
        v.net = netFrom(o);
        v.overrideRule = value(o, "overrideRule", false);
        v.at = placeFrom(o, "at");
        v.size = sizeFrom(o, "size", 2);
        v.hole = sizeFrom(o, "hole", 2);
        return v;
    });
    read(j, "areas", layout.areas, [](const json& o) {
        CopperArea a;
        a.net = netFrom(o);
        a.layer = copperFrom(need(o, "layer"));
        if (o.contains("fromEdge")) {
            a.fromEdge = sizeFrom(o, "fromEdge", 0);
        } else {
            a.outline = contourFrom(need(o, "outline"));
        }
        each(o, "cuts", [&](const json& cut) { a.cuts << contourFrom(cut); });
        a.distance = sizeFrom(o, "distance", 0);
        a.narrowest = sizeFrom(o, "narrowest", 0);
        a.pads = joinFrom(o, "pads", a.pads);
        a.holes = joinFrom(o, "holes", a.holes);
        a.vias = joinFrom(o, "vias", a.vias);
        if (o.contains("spokes")) {
            const json& s = o.at("spokes");
            a.spokes = value(s, "count", a.spokes);
            if (a.spokes < 1 || a.spokes > 16) {
                refuse("an area has too many spokes, or none");
            }
            a.spokeWidth = sizeFrom(s, "width");
            a.spokeGap = sizeFrom(s, "gap", 0);
            a.spokeAngle = angleFrom(s, "angle");
            a.fewestSpokes = value(s, "fewest", a.fewestSpokes);
            if (a.fewestSpokes < 0 || a.fewestSpokes > a.spokes) {
                refuse("an area asks for more spokes than it has");
            }
        }
        a.smallestIsland = o.contains("smallestIsland") ? sizeFrom(o, "smallestIsland", 0) : 0;
        a.order = value(o, "order", 0);
        return a;
    });
    read(j, "drawings", layout.drawings, [](const json& o) {
        Drawing d;
        d.print = printFrom(o, kBoardLimit);
        d.negative = value(o, "negative", false);
        if (o.contains("freeRing")) {
            d.freeRing = sizeFrom(o, "freeRing");
            if (!std::holds_alternative<PrintLine>(d.print.shape)) refuse("an alignment mark needs a dot");
        }
        return d;
    });
    read(j, "keepOuts", layout.keepOuts, [](const json& o) {
        KeepOut k;
        k.name = string(o, "name"); // these two of files from before there were sketches
        k.outline = o.contains("outline") ? outlineFrom(o) : QList<Point>();
        each(o, "layers", [&](const json& l) { k.layers << copperFrom(l); });
        k.tracks = value(o, "tracks", true);
        k.vias = value(o, "vias", true);
        k.areas = value(o, "areas", true);
        k.parts = value(o, "parts", true);
        k.height = o.contains("height") ? sizeFrom(o, "height", 0) : 0;
        return k;
    });
    return layout;
}

} // namespace bl::board
