#include "board/Check.h"

#include "board/PadFace.h"
#include "board/Taken.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>

namespace bl::board {

using planar::Area;
using planar::Bounds;
using planar::Distance;
using planar::Ring;

namespace {

constexpr int kNoNet = -1, kUnknownNet = -2; // unknown: a net of its own that the design does not have

enum class Role { Copper, Hole, Opening, Print, Room, KeepOut, Edge };
enum Forbids : unsigned { Tracks = 1, Vias = 2, Areas = 4, PartsToo = 8 };
enum Side : unsigned { Top = 1, Bottom = 2 };

// One shape of something on the board.
struct Item {
    Piece piece;
    Role role = Role::Copper;
    planar::Shape shape = planar::Circle{};
    unsigned layers = 0; // of copper, a bit for each from the top
    unsigned sides = 0;  // where a pad is open, print is, or a part stands
    int net = kNoNet;
    bool plated = true;
    bool isDrilled = false; // copper of a pad with a hole
    double angle = 0.0;     // of a pad
    Length opening = 0;   // how far the opening of a pad goes beyond it
    double height = 0.0;  // of a part in mm; 0: unknown
    unsigned forbids = 0; // of a keep-out
    Length below = 0;     // parts up to this height may stand in it
    Bounds box{};
};

// What two shapes owe each other.
struct Need {
    std::optional<Rule> rule;
    Scope from{};
    Layer layer{};
    Length limit = 0;
    Length grown = 0;       // what is measured goes beyond the shapes by this much in all
    bool enter = false;     // they may touch, and only not go into each other
    bool mayMerge = false;  // to touch is right again: two openings that are one
};

// Round shapes a nanometre thinner, so that touching differs from overlapping. False when there is nothing to take away.
bool thinner(planar::Shape& shape) {
    return std::visit([](auto& s) {
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(s)>, Area>) {
            return false;
        } else if constexpr (std::is_same_v<std::remove_cvref_t<decltype(s)>, planar::Circle>) {
            return s.radius > 0 && s.radius-- > 0;
        } else {
            return s.halfWidth > 0 && s.halfWidth-- > 0;
        }
    }, shape);
}

bool overlap(const planar::Shape& a, const planar::Shape& b) {
    const auto *one = std::get_if<Area>(&a), *other = std::get_if<Area>(&b);
    if (one && other) {
        return !one->intersect(*other).empty();
    }
    planar::Shape thin = a;
    if (thinner(thin)) {
        return planar::distance(thin, b).nm < 1.0;
    }
    thin = b;
    return thinner(thin) ? planar::distance(a, thin).nm < 1.0 : planar::distance(a, b).nm <= 0.0;
}

// Whether they keep it. `gap` is the distance between the shapes, `found` what is left between them as the rule measures it.
bool keeps(const Need& need, const planar::Shape& a, const planar::Shape& b, const Distance& gap, double& found) {
    found = std::max(0.0, gap.nm - static_cast<double>(need.grown));
    if (need.enter) {
        return gap.nm > 0.0 || !overlap(a, b);
    }
    return gap.nm - static_cast<double>(need.grown) >= static_cast<double>(need.limit) || (need.mayMerge && found <= 0.0);
}

Bounds boundsOf(Point a, Point b) {
    Bounds box;
    box.add(a);
    box.add(b);
    return box;
}
bool meet(const Bounds& a, const Bounds& b) {
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y;
}
Bounds grown(Bounds b, Length by) { return {b.low - Point{by, by}, b.high + Point{by, by}}; }

// Whether a box is certainly further from a line than that: the box round a long slanting track holds half the board.
bool isBeside(const planar::Line& line, const Bounds& box, Length room) {
    const double x = static_cast<double>(box.low.x + box.high.x) / 2.0 - static_cast<double>(line.start.x);
    const double y = static_cast<double>(box.low.y + box.high.y) / 2.0 - static_cast<double>(line.start.y);
    const auto way = line.end - line.start;
    const double u = static_cast<double>(way.x), v = static_cast<double>(way.y), squared = u * u + v * v;
    const double t = squared > 0.0 ? std::clamp((x * u + y * v) / squared, 0.0, 1.0) : 0.0;
    const double reach = std::hypot(static_cast<double>(box.high.x - box.low.x), static_cast<double>(box.high.y - box.low.y)) / 2.0 +
                         static_cast<double>(room + line.halfWidth) + 2.0;
    const double dx = x - t * u, dy = y - t * v;
    return dx * dx + dy * dy > reach * reach;
}

Point pointOf(const planar::Shape& shape) {
    if (const auto* line = std::get_if<planar::Line>(&shape)) return line->start;
    if (const auto* arc = std::get_if<planar::Arc>(&shape)) return arc->start;
    if (const auto* circle = std::get_if<planar::Circle>(&shape)) return circle->centre;
    return std::get<Area>(shape).rings()[0][0];
}

// A bar with round ends, or a disc.
planar::Shape barOf(Point at, Length width, Length height, double angle) {
    if (width == height) {
        return planar::Circle{at, width / 2};
    }
    const Length half = std::abs(width - height) / 2;
    const Point end = turned(width > height ? Point{half, 0} : Point{0, half}, angle);
    return planar::Line{at - end, at + end, std::min(width, height) / 2};
}
planar::Shape shapeOf(const Pad& pad) {
    if (pad.shape == PadShape::Circle || pad.shape == PadShape::Obround) {
        return barOf(pad.at, pad.size.x, pad.shape == PadShape::Circle ? pad.size.x : pad.size.y, pad.angle);
    }
    return copperOf(pad);
}
planar::Shape shapeOf(const Print& print) {
    if (const auto* line = std::get_if<PrintLine>(&print.shape)) {
        return planar::Line{line->from, line->to, line->width / 2};
    }
    return areaOf(print);
}
Area areaOf(const QList<Point>& outline) {
    const Ring ring(outline.begin(), outline.end());
    return ring.size() < 3 ? Area() : Area::clean(std::span(&ring, 1));
}

// Which of the points are inside, all at once: an edge is only compared with the points beside it.
std::vector<char> within(const Area& area, const std::vector<Point>& points) {
    std::vector<std::size_t> order(points.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    const auto height = [&](std::size_t i) { return points[i].y; };
    std::ranges::sort(order, {}, height);
    std::vector<char> in(points.size(), 0);
    for (const Ring& ring : area.rings()) {
        Point a = ring.back();
        for (const Point b : ring) {
            const Point low = a.y < b.y ? a : b, high = a.y < b.y ? b : a;
            for (auto it = std::ranges::lower_bound(order, low.y, {}, height); it != order.end() && points[*it].y < high.y; ++it) {
                const Point p = points[*it] - low, way = high - low;
                in[*it] ^= p.x * way.y < way.x * p.y;
            }
            a = b;
        }
    }
    return in;
}

struct Entry {
    double left = 0.0; // of the limit: below zero for what is wrong
    Breach breach;
};
using Found = std::map<std::tuple<Piece, Piece, int>, Entry>; // of each pair and rule, the worst

void put(Found& found, double left, Breach breach) {
    const auto [it, fresh] = found.try_emplace({breach.what, breach.other.value_or(Piece{}), breach.rule ? static_cast<int>(*breach.rule) : -1},
                                               Entry{left, breach});
    if (!fresh && left < it->second.left) {
        it->second = {left, std::move(breach)};
    }
}
void put(Found& found, const Piece& what, const Piece& other, const Need& need, Distance gap, double between) {
    gap.nm = between;
    put(found, need.enter ? -1e18 : between - static_cast<double>(need.limit),
        {what, other, need.rule, need.from, need.layer, need.limit, gap});
}
std::vector<Breach> inOrder(Found found) {
    std::vector<Entry> all;
    for (auto& [_, entry] : found) all.push_back(std::move(entry));
    std::ranges::stable_sort(all, {}, &Entry::left);
    std::vector<Breach> out;
    out.reserve(all.size());
    for (Entry& entry : all) out.push_back(std::move(entry.breach));
    return out;
}

} // namespace

struct Check::State {
    Parts parts; // with the design as it was last
    bool made = false;

    std::vector<Item> items;
    std::vector<int> free;
    planar::Neighbours index; // of their shapes, by their number
    QHash<QUuid, std::vector<int>> byId; // the edge has none
    std::optional<Area> board;
    QHash<QUuid, Area> filled;

    // Nets by number, and for each the number of its class. Classes that no rule names are all the same: number 0.
    QHash<QUuid, int> nets;
    std::vector<int> classOf;
    int fallback = 0;
    std::vector<QString> classes;
    struct Table {
        QList<Layer> layers; // where it is asked for
        std::vector<std::optional<Limit>> limits; // by layer, class, and the other's class for a distance between nets
    };
    std::array<Table, static_cast<std::size_t>(Rule::Count)> tables;
    std::vector<Length> reaches; // of a class: the largest distance it may have to keep from anything
    Length mostOpening = 0;

    const Layout& layout() const { return parts.design().layout; }
    unsigned allLayers() const { return (1u << layout().stack.copper.size()) - 1u; }
    unsigned bitOf(Layer layer) const {
        const int at = copperIndex(layout().stack, layer);
        return at < 0 ? 0u : 1u << at;
    }
    int classOfNet(int net) const { return net < 0 ? fallback : classOf[static_cast<std::size_t>(net)]; }
    int netOf(const QUuid& id) const { return id.isNull() ? kNoNet : nets.value(id, kUnknownNet); }

    // --- the rules -------------------------------------------------------------------------------------

    void readRules() {
        const Design& d = parts.design();
        classes = {QString(QChar(0xFFFF))}; // no class has this name
        const auto numberOf = [&](const QString& name) {
            const auto it = std::ranges::find(classes, name);
            return it == classes.end() ? 0 : static_cast<int>(it - classes.begin());
        };
        for (auto it = d.rules.rows().begin(); it != d.rules.rows().end(); ++it) {
            for (const QString& name : {it.key().first, it.key().second}) {
                if (!name.isEmpty() && numberOf(name) == 0) classes.push_back(name);
            }
        }
        fallback = numberOf(NetClasses::fallback());
        std::ranges::fill(classOf, fallback);
        const auto give = [&](const QUuid& net, const QString& name) {
            const int number = numberOf(name);
            const auto it = nets.constFind(net);
            if (it == nets.cend()) {
                nets.insert(net, static_cast<int>(classOf.size()));
                classOf.push_back(number);
            } else {
                classOf[static_cast<std::size_t>(it.value())] = number;
            }
        };
        for (const Net& net : d.circuit.nets) give(net.id, d.circuit.classes.of(net));
        for (const TakenNet& net : d.layout.nets) give(net.id, classFor(d.circuit.classes, net)); // as the board has them
        reaches.assign(classes.size(), 0);
        for (std::size_t r = 0; r < tables.size(); ++r) {
            const Rule rule = static_cast<Rule>(r);
            Table& table = tables[r];
            const auto kind = rule == Rule::MaskBridge ? LayerKind::Mask : LayerKind::Silkscreen;
            const bool outside = rule == Rule::MaskBridge || rule == Rule::SilkWidth || rule == Rule::SilkToPad;
            table.layers = outside ? QList<Layer>{Layer{kind, false}, Layer{kind, true}} : copperLayers(d.layout.stack);
            table.limits.clear();
            for (const Layer& layer : table.layers) {
                for (std::size_t a = 0; a < classes.size(); ++a) {
                    if (!isBetweenNets(rule)) {
                        table.limits.push_back(d.rules.find(rule, {classes[a], {}, layer}));
                        if (const auto& limit = table.limits.back(); limit && rule == Rule::Edge) {
                            reaches[a] = std::max(reaches[a], limit->value);
                        }
                        continue;
                    }
                    for (const QString& other : classes) {
                        table.limits.push_back(d.rules.find(rule, {classes[a], other, layer}));
                        if (const auto& limit = table.limits.back()) reaches[a] = std::max(reaches[a], limit->value);
                    }
                }
            }
        }
    }
    // The strictest of these layers. Limits of nothing are none.
    std::optional<Need> limit(Rule rule, unsigned layers, int net, int other = kNoNet) const {
        const Table& table = tables[static_cast<std::size_t>(rule)];
        const auto a = static_cast<std::size_t>(classOfNet(net)), b = static_cast<std::size_t>(classOfNet(other)), count = classes.size();
        std::optional<Need> best;
        for (std::size_t i = 0; layers >> i != 0 && i < static_cast<std::size_t>(table.layers.size()); ++i) {
            if ((layers >> i & 1u) == 0) {
                continue;
            }
            const auto& found = table.limits[isBetweenNets(rule) ? (i * count + a) * count + b : i * count + a];
            if (found && found->value > 0 && (!best || (isMost(rule) ? found->value < best->limit : found->value > best->limit))) {
                best = Need{.rule = rule, .from = found->from, .layer = table.layers[static_cast<qsizetype>(i)], .limit = found->value};
            }
        }
        return best;
    }

    // --- what is on the board --------------------------------------------------------------------------

    static void add(std::vector<Item>& to, Item item) {
        try {
            item.box = planar::bounds(item.shape);
        } catch (const std::exception&) { // further out than there can be anything
            return;
        }
        if (!item.box.empty()) {
            to.push_back(std::move(item));
        }
    }

    std::vector<Item> itemsOf(const Track& t) const {
        std::vector<Item> all;
        if (const unsigned bit = bitOf(t.layer)) {
            const std::vector<Point> way = along(t); // of an arc too: this is where its copper is
            for (std::size_t i = 1; i < way.size(); ++i) {
                add(all, {.piece = {Piece::Kind::Track, t.id}, .shape = planar::Line{way[i - 1], way[i], t.width / 2}, .layers = bit, .net = netOf(t.net)});
            }
        }
        return all;
    }
    std::vector<Item> itemsOf(const Via& v) const {
        std::vector<Item> all;
        Item copper{.piece = {Piece::Kind::Via, v.id}, .shape = planar::Circle{v.at, v.size / 2}, .layers = allLayers(), .net = netOf(v.net)};
        if (layout().stack.openVias) {
            copper.sides = Top | Bottom;
            copper.opening = (openingOf(v) - v.size) / 2;
        }
        add(all, copper);
        Item hole = std::move(copper);
        hole.sides = 0;
        hole.opening = 0;
        hole.role = Role::Hole;
        hole.shape = planar::Circle{v.at, v.hole / 2};
        add(all, std::move(hole));
        return all;
    }
    void addPrint(std::vector<Item>& all, const Print& print, const Piece& piece) const {
        Item item{.piece = piece};
        const unsigned side = print.layer.bottom ? Bottom : Top;
        if (print.layer.kind == LayerKind::Copper) {
            item.layers = bitOf(print.layer);
        } else if (print.layer.kind == LayerKind::Mask) {
            item.role = Role::Opening;
            item.sides = side;
        } else if (print.layer.kind == LayerKind::Silkscreen) {
            item.role = Role::Print;
            item.sides = side;
        }
        if (item.layers != 0 || item.sides != 0) try {
            item.shape = shapeOf(print);
            add(all, std::move(item));
        } catch (const std::exception&) { // as in add()
        }
    }
    std::vector<Item> itemsOf(const Drawing& d) const {
        std::vector<Item> all;
        if (d.negative) return all;
        if (d.freeRing) {
            auto dot = std::get<PrintLine>(d.print.shape);
            dot.width += 2 * d.freeRing;
            addPrint(all, {d.print.layer, dot}, {Piece::Kind::Drawing, d.id});
            addPrint(all, {{LayerKind::Mask, d.print.layer.bottom}, dot}, {Piece::Kind::Drawing, d.id});
        } else {
            addPrint(all, d.print, {Piece::Kind::Drawing, d.id});
        }
        return all;
    }
    std::vector<Item> itemsOf(const Placement& p) const {
        std::vector<Item> all;
        Bounds room;
        for (const PlacedPad& placed : parts.pads(p)) {
            const Pad& pad = placed.pad;
            const Piece piece{Piece::Kind::Pad, p.id, placed.index};
            try {
                const bool drilled = pad.hole && !pad.hole->plated && copperOf(pad).empty(); // nothing but a hole
                Item item{.piece = piece, .net = netOf(placed.net), .isDrilled = pad.hole.has_value(), .angle = pad.angle};
                item.layers = pad.hole ? allLayers() : bitOf({LayerKind::Copper, pad.bottom});
                if (!drilled && item.layers != 0) {
                    item.shape = shapeOf(pad);
                    item.sides = (isOn(pad, {LayerKind::Mask}) ? Top : 0u) | (isOn(pad, {LayerKind::Mask, true}) ? Bottom : 0u);
                    item.opening = maskGrowth(pad);
                    add(all, item);
                }
                if (pad.hole) {
                    item.role = Role::Hole;
                    item.plated = pad.hole->plated;
                    item.sides = 0;
                    item.shape = barOf(pad.at, pad.hole->width, pad.hole->height, pad.angle);
                    add(all, std::move(item));
                }
            } catch (const std::exception&) { // as in add()
            }
        }
        for (const Item& item : all) {
            room.add(item.box.low);
            room.add(item.box.high);
        }
        int index = 0;
        for (const Print& print : parts.prints(p)) {
            addPrint(all, print, {Piece::Kind::Print, p.id, index++});
        }
        Item taken{.piece = {Piece::Kind::Room, p.id}, .role = Role::Room, .sides = p.place.bottom ? Bottom : Top};
        if (const Footprint* f = parts.footprint(p)) taken.height = f->body.height;
        try {
            Area outline = areaOf(parts.courtyard(p));
            if (outline.empty() && !room.empty() && room.low.x < room.high.x && room.low.y < room.high.y) {
                outline = Area::rectangle(room.low, room.high);
            }
            taken.shape = std::move(outline);
            add(all, std::move(taken));
        } catch (const std::exception&) { // as in add()
        }
        return all;
    }
    std::vector<Item> itemsOf(const KeepOut& k) const {
        std::vector<Item> all;
        Item item{.piece = {Piece::Kind::KeepOut, k.id}, .role = Role::KeepOut, .below = k.height};
        item.forbids = (k.tracks ? Tracks : 0u) | (k.vias ? Vias : 0u) | (k.areas ? Areas : 0u) | (k.parts ? PartsToo : 0u);
        for (const Layer& layer : k.layers) {
            item.layers |= bitOf(layer);
            if (layer.kind == LayerKind::Copper && layer.inner == 0) item.sides |= layer.bottom ? Bottom : Top;
        }
        if (k.layers.isEmpty()) {
            item.layers = allLayers();
            item.sides = Top | Bottom;
        }
        try {
            item.shape = areaOf(k.outline);
            add(all, std::move(item));
        } catch (const std::exception&) { // as in add()
        }
        return all;
    }

    void keep(const QUuid& id, std::vector<Item> fresh) {
        for (Item& item : fresh) {
            int at = static_cast<int>(items.size());
            if (free.empty()) {
                items.emplace_back();
            } else {
                at = free.back();
                free.pop_back();
            }
            if (item.sides != 0) mostOpening = std::max(mostOpening, item.opening);
            index.put(at, item.shape);
            items[static_cast<std::size_t>(at)] = std::move(item);
            byId[id].push_back(at);
        }
    }
    void drop(const QUuid& id) {
        for (int at : byId.take(id)) {
            index.remove(at);
            items[static_cast<std::size_t>(at)] = {};
            free.push_back(at);
        }
    }
    template <class T> void renew(const SharedMap<T>& things, const QUuid& id, const QUuid T::* net) {
        drop(id);
        if (const T* thing = things.find(id)) {
            know(thing->*net);
            keep(id, itemsOf(*thing));
        }
    }
    template <class T> void renew(const SharedMap<T>& things, const QUuid& id) {
        drop(id);
        if (const T* thing = things.find(id)) keep(id, itemsOf(*thing));
    }
    void know(const QUuid& net) { // one that the circuit does not have
        if (!net.isNull() && !nets.contains(net)) {
            nets.insert(net, static_cast<int>(classOf.size()));
            classOf.push_back(fallback);
        }
    }
    std::vector<Item> itemsOf(const BoardHole& h) const {
        std::vector<Item> all;
        Item item{.piece = {Piece::Kind::Hole, h.id}, .role = Role::Hole, .layers = allLayers()};
        item.plated = h.plated;
        item.shape = h.isSlot() ? planar::Shape(planar::Line{h.from, h.to, h.size / 2}) : planar::Shape(planar::Circle{h.from, h.size / 2});
        add(all, std::move(item));
        return all;
    }
    std::vector<QUuid> holes;
    void takeForm(const Form& form) {
        board = form.shape && !form.shape->board.empty() ? std::optional(form.shape->board) : std::nullopt;
        for (const QUuid& id : std::exchange(holes, {})) drop(id);
        if (form.shape) {
            for (const BoardHole& hole : form.shape->holes) {
                keep(hole.id, itemsOf(hole));
                holes.push_back(hole.id);
            }
        }
        setEdge();
    }
    void setEdge() {
        drop({});
        if (!board) {
            return;
        }
        std::vector<Item> all;
        for (const Ring& ring : board->rings()) {
            Point last = ring.back();
            for (const Point p : ring) {
                add(all, {.piece = {Piece::Kind::Edge, {}}, .role = Role::Edge, .shape = planar::Line{last, p, 0}, .layers = ~0u});
                last = p;
            }
        }
        keep({}, std::move(all));
    }

    // --- what they owe each other ----------------------------------------------------------------------

    template <class F> void needs(const Item& one, const Item& two, F&& f) const {
        const Item &a = one.role <= two.role ? one : two, &b = one.role <= two.role ? two : one;
        const unsigned layers = a.layers & b.layers, sides = a.sides & b.sides;
        const bool apart = a.net == kNoNet || a.net != b.net;
        const auto say = [&](std::optional<Need> need) {
            if (need) f(*need);
        };
        const auto bridge = [&] { // of mask between two openings
            auto need = limit(Rule::MaskBridge, sides, a.net);
            if (const auto other = limit(Rule::MaskBridge, sides, b.net); other && (!need || other->limit > need->limit)) need = other;
            if (need) {
                need->grown = a.opening + b.opening;
                need->mayMerge = !apart;
                f(*need);
            }
        };
        const auto enters = [&](bool forbidden) {
            if (forbidden) f(Need{.layer = layerOf(layers, sides), .enter = true});
        };
        if (a.role == Role::Copper && b.role == Role::Copper) {
            if (layers != 0 && apart) {
                const bool pad = a.piece.kind == Piece::Kind::Pad, other = b.piece.kind == Piece::Kind::Pad;
                const bool track = a.piece.kind == Piece::Kind::Track || b.piece.kind == Piece::Kind::Track;
                std::optional<Need> need = limit(Rule::Clearance, layers, a.net, b.net);
                if (pad && other) {
                    const auto own = limit(Rule::PadClearance, layers, a.net, b.net);
                    const bool general = need && need->from.first.isEmpty() && a.piece.id == b.piece.id;
                    if (own && (!need || general || own->limit > need->limit)) need = own;
                } else if ((pad || other) && track) {
                    if (const auto own = limit(Rule::PadTrack, layers, a.net, b.net); own && (!need || own->limit > need->limit)) need = own;
                }
                f(need.value_or(Need{.rule = Rule::Clearance, .layer = layerOf(layers, 0), .limit = 1})); // never touching
            }
            if (sides != 0) bridge();
        } else if (a.role == Role::Copper && b.role == Role::Hole) {
            if (layers != 0 && (apart || !b.plated)) say(limit(Rule::HoleClearance, layers, a.net, b.net));
        } else if (a.role == Role::Hole && b.role == Role::Hole) {
            const bool vias = a.piece.kind == Piece::Kind::Via && b.piece.kind == Piece::Kind::Via;
            say(limit(vias ? Rule::ViaSpacing : Rule::HoleSpacing, layers, a.net, b.net));
        } else if (b.role == Role::Opening && (a.role == Role::Copper || a.role == Role::Opening)) {
            if (sides != 0) bridge();
        } else if (a.role == Role::Copper && b.role == Role::Print) {
            if (sides != 0) say(limit(Rule::SilkToPad, sides, a.net));
        } else if (a.role == Role::Room && b.role == Role::Room) {
            enters(sides != 0);
        } else if (a.role == Role::Copper && b.role == Role::KeepOut) {
            const auto kind = a.piece.kind;
            const unsigned what = kind == Piece::Kind::Via ? Vias : kind == Piece::Kind::Area ? Areas : kind == Piece::Kind::Pad ? 0u : Tracks;
            enters(layers != 0 && (b.forbids & what) != 0); // pads are where their part is
        } else if (a.role == Role::Room && b.role == Role::KeepOut) {
            const bool low = b.below > 0 && a.height > 0.0 && planar::fromMm(a.height) <= b.below;
            enters(sides != 0 && (b.forbids & PartsToo) != 0 && !low);
        } else if (a.role == Role::Copper && b.role == Role::Edge) {
            if (const auto need = limit(Rule::Edge, a.layers, a.net)) {
                f(*need);
            } else {
                f(Need{.rule = Rule::Edge, .layer = layerOf(a.layers, 0), .enter = true});
            }
        }
    }
    Layer layerOf(unsigned layers, unsigned sides) const {
        const QList<Layer> copper = copperLayers(layout().stack);
        for (qsizetype i = 0; i < copper.size(); ++i) {
            if ((layers >> i & 1u) != 0) return copper[i];
        }
        return {LayerKind::Copper, sides == Bottom};
    }

    Length roomOf(const Item& item) const {
        Length room = reaches[static_cast<std::size_t>(classOfNet(item.net))];
        const auto most = [&](Rule rule) {
            Length length = 0;
            for (const auto& limit : tables[static_cast<std::size_t>(rule)].limits) length = std::max(length, limit ? limit->value : 0);
            return length;
        };
        if (item.sides != 0) {
            room = std::max({room, most(Rule::SilkToPad), most(Rule::MaskBridge) + std::max<Length>(0, item.opening) + mostOpening});
        }
        return room;
    }

    // Calls f(number, need) for all that something may be in the way of, and may be too near to it.
    template <class F> void around(const Item& mine, const Ids& without, bool inside, F&& f) const {
        const Length room = roomOf(mine);
        const auto* line = std::get_if<planar::Line>(&mine.shape);
        for (int at : index.about(mine.box, room)) {
            const Item& other = items[static_cast<std::size_t>(at)];
            if (other.role != Role::Edge) {
                if (other.piece.id == mine.piece.id) {
                    if (!inside || !(mine.piece < other.piece)) continue; // each pair once
                } else if (without.contains(other.piece.id)) {
                    continue;
                }
            }
            if (line && isBeside(*line, other.box, room)) {
                continue;
            }
            needs(mine, other, [&](const Need& need) { f(at, need); });
        }
    }
    void look(const std::vector<Item>& all, const Ids& without, bool inside, Found& found) const {
        for (const Item& mine : all) {
            int last = -1;
            Distance gap;
            around(mine, without, inside, [&](int at, const Need& need) {
                const planar::Shape& shape = index.at(at);
                if (at != last) {
                    gap = planar::distance(mine.shape, shape);
                    last = at;
                }
                if (double between = 0.0; !keeps(need, mine.shape, shape, gap, between)) {
                    put(found, mine.piece, items[static_cast<std::size_t>(at)].piece, need, gap, between);
                }
            });
            if (mine.role == Role::Copper) lookOutside(mine.piece, pointOf(mine.shape), mine.layers, mine.net, found);
        }
    }
    bool lookOutside(const Piece& piece, Point at, unsigned layers, int net, Found& found) const {
        if (!board || board->contains(at)) {
            return false;
        }
        const Need need = limit(Rule::Edge, layers, net).value_or(Need{.rule = Rule::Edge, .layer = layerOf(layers, 0)});
        put(found, piece, {Piece::Kind::Edge, {}}, need, {0.0, at, at}, 0.0);
        return true;
    }

    void touching(const Item& mine, std::vector<Piece>& found) const {
        const auto look = [&](const planar::Bounds& box) {
            for (const int at : index.about(box, 0)) {
                const Item& other = items[static_cast<std::size_t>(at)];
                const auto kind = other.piece.kind;
                if (other.role == Role::Copper && (other.layers & mine.layers) != 0 && other.piece.id != mine.piece.id &&
                    (kind == Piece::Kind::Pad || kind == Piece::Kind::Track || kind == Piece::Kind::Via) &&
                    std::ranges::find(found, other.piece) == found.end() && planar::distance(mine.shape, index.at(at)).nm <= 0.0) {
                    found.push_back(other.piece);
                }
            }
        };
        const auto* line = std::get_if<planar::Line>(&mine.shape);
        const Point way = line ? line->end - line->start : Point{};
        const Length steps = 1 + std::min(std::abs(way.x), std::abs(way.y)) / (3 * planar::kPerMm);
        if (steps == 1) {
            look(mine.box);
            return;
        }
        for (Length i = 0; i < steps; ++i) { // the box of a long slanting track has half the board in it
            planar::Bounds box;
            for (const Length k : {i, i + 1}) {
                const Point at = line->start + Point{way.x * k / steps, way.y * k / steps};
                box.add(at - Point{line->halfWidth + 1, line->halfWidth + 1});
                box.add(at + Point{line->halfWidth + 1, line->halfWidth + 1});
            }
            look(box);
        }
    }

    // --- sizes -----------------------------------------------------------------------------------------

    void size(Found& found, const Piece& what, Rule rule, unsigned layers, int net, double size, Point at) const {
        const auto need = limit(rule, layers, net);
        if (!need) {
            return;
        }
        if (const double left = (size - static_cast<double>(need->limit)) * (isMost(rule) ? -1.0 : 1.0); left < 0.0) {
            put(found, left, {what, {}, rule, need->from, need->layer, need->limit, {size, at, at}});
        }
    }
    void sizes(Found& found, const Track& t) const {
        const auto width = static_cast<double>(t.width);
        size(found, {Piece::Kind::Track, t.id}, Rule::TrackMin, bitOf(t.layer), netOf(t.net), width, t.from);
        size(found, {Piece::Kind::Track, t.id}, Rule::TrackMax, bitOf(t.layer), netOf(t.net), width, t.from);
    }
    void sizes(Found& found, const Via& v) const {
        const auto ask = [&](Rule rule, double length) { size(found, {Piece::Kind::Via, v.id}, rule, allLayers(), netOf(v.net), length, v.at); };
        ask(Rule::ViaHoleMin, static_cast<double>(v.hole));
        ask(Rule::HoleMin, static_cast<double>(v.hole));
        ask(Rule::HoleMax, static_cast<double>(v.hole));
        ask(Rule::ViaDiameterMin, static_cast<double>(v.size));
        ask(Rule::ViaRing, static_cast<double>(v.size - v.hole) / 2.0);
    }
    void sizes(Found& found, const Print& print, const Piece& piece) const {
        const double width = std::visit([](const auto& s) {
            if constexpr (requires { s.width; }) return static_cast<double>(s.width);
            else return std::numeric_limits<double>::infinity(); // an area has none
        }, print.shape);
        if (std::isinf(width)) {
            return;
        }
        const Point at = std::visit([](const auto& s) {
            if constexpr (requires { s.from.x; }) return s.from;
            else if constexpr (requires { s.centre; }) return s.centre;
            else if constexpr (requires { s.at; }) return s.at;
            else return Point{};
        }, print.shape);
        if (print.layer.kind == LayerKind::Silkscreen) {
            size(found, piece, Rule::SilkWidth, print.layer.bottom ? Bottom : Top, kNoNet, width, at);
        } else if (print.layer.kind == LayerKind::Copper) {
            size(found, piece, Rule::TrackMin, bitOf(print.layer), kNoNet, width, at);
        }
    }
    void sizes(Found& found, const BoardHole& h) const {
        const auto ask = [&](Rule rule) { size(found, {Piece::Kind::Hole, h.id}, rule, allLayers(), kNoNet, static_cast<double>(h.size), h.from); };
        ask(h.plated ? Rule::HoleMin : Rule::UnplatedMin);
        if (h.plated) ask(Rule::HoleMax); // a larger one without plating is milled, as the edge is
    }
    void sizes(Found& found, const Drawing& d) const { sizes(found, d.print, {Piece::Kind::Drawing, d.id}); }
    void sizes(Found& found, const Placement& p) const {
        for (const PlacedPad& placed : parts.pads(p)) {
            const Pad& pad = placed.pad;
            if (!pad.hole) {
                continue;
            }
            const Hole& hole = *pad.hole;
            const auto ask = [&](Rule rule, double length) {
                size(found, {Piece::Kind::Pad, p.id, placed.index}, rule, allLayers(), netOf(placed.net), length, pad.at);
            };
            ask(hole.plated ? Rule::HoleMin : Rule::UnplatedMin, static_cast<double>(std::min(hole.width, hole.height)));
            ask(Rule::HoleMax, static_cast<double>(std::min(hole.width, hole.height))); // the tool that makes a slot is as wide as it
            if (hole.plated) ask(Rule::Ring, ringOf(pad));
        }
        int index = 0;
        for (const Print& print : parts.prints(p)) {
            sizes(found, print, {Piece::Kind::Print, p.id, index++});
        }
    }
    // The least copper round the hole of a pad.
    static double ringOf(const Pad& pad) {
        const Hole& hole = *pad.hole;
        if (pad.shape != PadShape::Polygon) { // the hole has round ends, so corners are never nearer than sides
            const Length height = pad.shape == PadShape::Circle ? pad.size.x : pad.size.y;
            return static_cast<double>(std::max<Length>(0, std::min(pad.size.x - hole.width, height - hole.height))) / 2.0;
        }
        try {
            const planar::Shape round = barOf(pad.at, hole.width, hole.height, pad.angle);
            const Area copper = copperOf(pad);
            double least = copper.contains(pad.at) ? std::numeric_limits<double>::infinity() : 0.0;
            for (const Ring& ring : copper.rings()) {
                Point last = ring.back();
                for (const Point p : ring) {
                    least = std::min(least, planar::distance(round, planar::Line{last, p, 0}).nm);
                    last = p;
                }
            }
            return least;
        } catch (const std::exception&) {
            return 0.0;
        }
    }

    // --- questions -------------------------------------------------------------------------------------

    template <class T> Found breaches(const T& thing, const Ids& without, bool inside) const {
        Found found;
        sizes(found, thing);
        look(itemsOf(thing), without, inside, found);
        return found;
    }

    Found breaches(const CopperArea& area, const Area& copper, const Ids& without) const {
        Found found;
        const unsigned layer = bitOf(area.layer);
        const Bounds box = copper.bounds();
        if (layer == 0 || box.empty()) {
            return found;
        }
        Item edge{.piece = {Piece::Kind::Area, area.id}, .layers = layer, .net = netOf(area.net)};
        const Length room = roomOf(edge);

        // What reaches over its border, or is too near to it.
        std::vector<Item> border;
        for (const Ring& ring : copper.rings()) {
            Point last = ring.back();
            for (const Point p : ring) {
                edge.shape = planar::Line{last, p, 0};
                edge.box = boundsOf(last, p);
                border.push_back(edge);
                last = p;
            }
            lookOutside(edge.piece, ring.front(), layer, edge.net, found);
        }
        for (const Item& piece : border) {
            around(piece, without, false, [&](int at, const Need& need) {
                if (need.enter && items[static_cast<std::size_t>(at)].role == Role::KeepOut) {
                    return; // below, with all of it at once
                }
                const planar::Shape& shape = index.at(at);
                const Distance gap = planar::distance(piece.shape, shape);
                if (double between = 0.0; !keeps(need, piece.shape, shape, gap, between)) {
                    put(found, piece.piece, items[static_cast<std::size_t>(at)].piece, need, gap, between);
                }
            });
        }

        // What lies in it without touching the border, and where it may not be.
        std::vector<int> others;
        std::vector<Point> places;
        for (int at : index.about(box, 0)) {
            const Item& other = items[static_cast<std::size_t>(at)];
            if (other.role == Role::Edge || other.piece.id == area.id || without.contains(other.piece.id)) {
                continue;
            }
            bool owes = false;
            needs(edge, other, [&](const Need& need) {
                if (!need.enter) {
                    owes = true;
                } else if (!copper.intersect(std::get<Area>(other.shape)).empty()) {
                    put(found, edge.piece, other.piece, need, {0.0, pointOf(other.shape), pointOf(other.shape)}, 0.0);
                }
            });
            if (owes) {
                others.push_back(at);
                places.push_back(pointOf(other.shape));
            }
        }
        const std::vector<char> in = within(copper, places);
        for (std::size_t i = 0; i < others.size(); ++i) {
            if (in[i]) {
                const Item& other = items[static_cast<std::size_t>(others[i])];
                needs(edge, other, [&](const Need& need) { put(found, edge.piece, other.piece, need, {0.0, places[i], places[i]}, 0.0); });
            }
        }

        // The other areas of its layer.
        for (auto it = filled.cbegin(); it != filled.cend(); ++it) {
            const CopperArea* other = layout().areas.find(it.key());
            if (!other || other->id == area.id || without.contains(other->id) || !(other->layer == area.layer) ||
                !meet(grown(box, room), it->bounds())) {
                continue;
            }
            const Item theirs{.piece = {Piece::Kind::Area, other->id}, .layers = layer, .net = netOf(other->net)};
            needs(edge, theirs, [&](const Need& need) {
                const Distance gap = between(copper, *it, need.limit);
                if (gap.nm < static_cast<double>(need.limit)) put(found, edge.piece, theirs.piece, need, gap, gap.nm);
            });
        }
        return found;
    }
    // The distance between two large areas, as far as it is below the limit.
    static Distance between(const Area& a, const Area& b, Length limit) {
        for (const auto& [area, other] : {std::pair(&a, &b), std::pair(&b, &a)}) {
            for (const Ring& ring : other->rings()) {
                if (area->contains(ring.front())) return {0.0, ring.front(), ring.front()};
            }
        }
        const Bounds box = grown(a.bounds(), limit);
        planar::Neighbours edges;
        int count = 0;
        for (const Ring& ring : b.rings()) {
            Point last = ring.back();
            for (const Point p : ring) {
                if (meet(boundsOf(last, p), box)) edges.put(count++, planar::Line{last, p, 0});
                last = p;
            }
        }
        Distance best;
        for (const Ring& ring : a.rings()) {
            Point last = ring.back();
            for (const Point p : ring) {
                const auto hits = edges.within(planar::Line{last, p, 0}, limit);
                if (!hits.empty() && hits.front().gap.nm < best.nm) best = hits.front().gap;
                last = p;
            }
        }
        return best;
    }
};

Check::Check() : m(std::make_unique<State>()) {}
Check::~Check() = default;
Check::Check(Check&&) noexcept = default;
Check& Check::operator=(Check&&) noexcept = default;

void Check::follow(const Design& now) {
    const Design& before = m->parts.design();
    const bool form = before.form.shape != now.form.shape;
    const bool all = !m->made || !(before.layout.stack == now.layout.stack);
    const bool rules = all || before.circuit.nets.constData() != now.circuit.nets.constData() ||
                       !(before.circuit.classes == now.circuit.classes) || !(before.rules == now.rules) ||
                       !(before.layout.nets == now.layout.nets);
    LayoutChange change;
    if (all) {
        m->items.clear();
        m->free.clear();
        m->byId.clear();
        m->index = {};
        m->mostOpening = 0;
        const auto list = [](const auto& items, std::vector<QUuid>& ids) {
            for (const auto& item : items) ids.push_back(item.id);
        };
        list(now.layout.placements, change.placements);
        list(now.layout.tracks, change.tracks);
        list(now.layout.vias, change.vias);
        list(now.layout.drawings, change.drawings);
        list(now.layout.keepOuts, change.keepOuts);
    } else {
        change = changesBetween(before, now);
    }
    m->made = true;
    m->parts.follow(now);
    if (rules) {
        m->readRules();
    }
    const Layout& layout = m->layout();
    for (const QUuid& id : change.placements) m->renew(layout.placements, id);
    for (const QUuid& id : change.tracks) m->renew(layout.tracks, id, &Track::net);
    for (const QUuid& id : change.vias) m->renew(layout.vias, id, &Via::net);
    for (const QUuid& id : change.drawings) m->renew(layout.drawings, id);
    for (const QUuid& id : change.keepOuts) m->renew(layout.keepOuts, id);
    for (const QUuid& id : change.areas) {
        if (const CopperArea* area = layout.areas.find(id)) {
            m->know(area->net);
        } else {
            m->filled.remove(id);
        }
    }
    if (all) {
        for (const CopperArea& area : layout.areas) m->know(area.net);
        m->holes.clear();
    }
    if (form || (all && now.form.shape)) {
        m->takeForm(now.form);
    } else if (all) {
        m->setEdge();
    }
}

void Check::setBoard(Area inside) {
    m->board = std::move(inside);
    m->setEdge();
}

void Check::setCopper(const QUuid& area, Area copper) {
    if (copper.empty()) {
        m->filled.remove(area);
    } else {
        m->filled.insert(area, std::move(copper));
    }
}

std::vector<Breach> Check::of(const Track& track, const Ids& without) const { return inOrder(m->breaches(track, without, false)); }
std::vector<Breach> Check::of(const Via& via, const Ids& without) const { return inOrder(m->breaches(via, without, false)); }
std::vector<Breach> Check::of(const Placement& part, const Ids& without) const { return inOrder(m->breaches(part, without, false)); }
std::vector<Breach> Check::of(const Drawing& drawing, const Ids& without) const { return inOrder(m->breaches(drawing, without, false)); }
std::vector<Breach> Check::of(const BoardHole& hole, const Ids& without) const { return inOrder(m->breaches(hole, without, false)); }
std::vector<Breach> Check::of(const CopperArea& area, const Area& copper, const Ids& without) const {
    return inOrder(m->breaches(area, copper, without));
}

std::vector<Piece> Check::touching(const QUuid& id) const {
    std::vector<Piece> found;
    for (const int at : m->byId.value(id)) {
        if (const Item& mine = m->items[static_cast<std::size_t>(at)]; mine.role == Role::Copper) {
            m->touching(mine, found);
        }
    }
    std::ranges::sort(found);
    return found;
}
std::vector<Piece> Check::touching(Point at, Length size, Layer layer) const {
    std::vector<Item> disc;
    State::add(disc, {.shape = planar::Circle{at, size / 2}, .layers = m->bitOf(layer)});
    std::vector<Piece> found;
    for (const Item& mine : disc) {
        m->touching(mine, found);
    }
    std::ranges::sort(found);
    return found;
}

std::vector<Breach> Check::at(const QUuid& id) const {
    const Layout& layout = m->layout();
    if (const auto* track = layout.tracks.find(id)) return inOrder(m->breaches(*track, {}, true));
    if (const auto* via = layout.vias.find(id)) return inOrder(m->breaches(*via, {}, true));
    if (const auto* part = layout.placements.find(id)) return inOrder(m->breaches(*part, {}, true));
    if (const auto* drawing = layout.drawings.find(id)) return inOrder(m->breaches(*drawing, {}, true));
    if (const auto* area = layout.areas.find(id)) return inOrder(m->breaches(*area, m->filled.value(id), {}));
    if (const auto shape = m->parts.design().form.shape) {
        if (const auto* hole = shape->hole(id)) return inOrder(m->breaches(*hole, {}, true));
    }
    return {};
}

std::vector<Check::Near> Check::round(const CopperArea& area, const Bounds& box) const {
    std::vector<Near> all;
    Item mine{.piece = {Piece::Kind::Area, area.id}, .layers = m->bitOf(area.layer), .net = m->netOf(area.net)};
    if (mine.layers == 0 || box.empty()) {
        return all;
    }
    const auto own = m->limit(Rule::Clearance, mine.layers, mine.net, mine.net);
    for (const int at : m->index.about(box, std::max(m->roomOf(mine), area.distance))) {
        const Item& item = m->items[static_cast<std::size_t>(at)];
        Near near{item.piece, &m->index.at(at), item.role == Role::Hole, false, item.isDrilled, item.angle};
        if (item.role == Role::Copper && (item.layers & mine.layers) != 0 && mine.net != kNoNet && item.net == mine.net) {
            near.isOwn = true;
            near.distance = std::max(own ? own->limit : 0, area.distance);
            all.push_back(near);
            continue;
        }
        bool isNear = false;
        m->needs(mine, item, [&](const Need& need) {
            isNear = true;
            near.distance = std::max(near.distance, need.enter ? 0 : need.limit);
        });
        // Without a rule for it there is still no copper where a hole is.
        isNear = isNear || (near.isHole && (item.layers & mine.layers) != 0 && (!item.plated || item.net == kNoNet || item.net != mine.net));
        if (item.role == Role::Copper || near.isHole) near.distance = std::max(near.distance, area.distance);
        if (isNear) all.push_back(near);
    }
    return all;
}

Length Check::distance(const CopperArea& one, const CopperArea& other) const {
    const unsigned layer = m->bitOf(one.layer);
    if (one.net == other.net && !one.net.isNull()) {
        return 0;
    }
    const auto rule = m->limit(Rule::Clearance, layer, m->netOf(one.net), m->netOf(other.net));
    return std::max({rule ? rule->limit : 1, one.distance, other.distance});
}

Check::Stop Check::reach(const Track& track, const Ids& without) const {
    Track straight = track;
    straight.over.reset();
    const std::vector<Item> all = m->itemsOf(straight);
    if (all.empty()) {
        return {track.from, {}};
    }
    const Item& mine = all.front();
    Found outside;
    if (m->lookOutside(mine.piece, track.from, mine.layers, mine.net, outside)) {
        return {track.from, outside.begin()->second.breach};
    }

    struct Block {
        int at;
        Need need;
    };
    std::vector<Block> blocks;
    m->around(mine, without, false, [&](int at, const Need& need) { blocks.push_back({at, need}); });

    // The longer the track, the nearer it is to everything. So for each thing the way that is left is halved until it ends a
    // nanometre before that is in the way.
    const Point way = track.to - track.from;
    const Length steps = std::max(std::abs(way.x), std::abs(way.y));
    const auto after = [&](Length k) {
        const auto part = [&](Length whole) { return (whole * k + (whole < 0 ? -steps : steps) / 2) / steps; };
        return steps == 0 ? track.from : track.from + Point{part(way.x), part(way.y)};
    };
    Distance gap;
    double between = 0.0;
    const auto isClear = [&](const Block& block, Length k) {
        const planar::Shape line = planar::Line{track.from, after(k), track.width / 2};
        const planar::Shape& shape = m->index.at(block.at);
        gap = planar::distance(line, shape);
        return keeps(block.need, line, shape, gap, between);
    };
    Length free = steps;
    const Block* by = nullptr;
    for (bool again = true; again;) { // places are whole nanometres, so a shorter track may lie a hair nearer after all
        again = false;
        for (const Block& block : blocks) {
            if (isClear(block, free)) {
                continue;
            }
            by = &block;
            Length blocked = free;
            if (free == 0 || !isClear(block, 0)) {
                free = 0;
                again = false;
                break;
            }
            for (free = 0; blocked - free > 1;) {
                const Length middle = free + (blocked - free) / 2;
                (isClear(block, middle) ? free : blocked) = middle;
            }
            again = true;
        }
    }
    if (!by) {
        return {track.to, {}};
    }
    isClear(*by, free);
    Distance found = gap;
    found.nm = between;
    return {after(free), Breach{mine.piece, m->items[static_cast<std::size_t>(by->at)].piece, by->need.rule, by->need.from, by->need.layer, by->need.limit, found}};
}

} // namespace bl::board
