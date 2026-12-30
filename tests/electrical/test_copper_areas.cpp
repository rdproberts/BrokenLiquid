// Copper areas: what they are filled with against a slow calculation, their order, spokes and islands, filling again only where
// something changed, in the background, and what files keep of it.

#include "bench/CopperBoard.h"
#include "bench/Fonts.h"
#include "board/BoardDocument.h"
#include "board/Check.h"
#include "board/CopperFill.h"
#include "board/DesignFile.h"
#include "board/FormEdit.h"
#include "planar/Pieces.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <random>

namespace bl::board {
namespace {

using bench::idOf;
using planar::Area;

constexpr Length um = 1000, mm = planar::kPerMm;
const Layer kTop{}, kBottom{LayerKind::Copper, true};

Point at(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }
Contour box(double x, double y, double right, double top) { return {at(x, y), at(right, y), at(right, top), at(x, top)}; }

Area copperOn(const Design& d, const QUuid& area) {
    const auto filling = d.fillings.value(area);
    return filling ? filling->copper : Area();
}

// --- small boards made by hand --------------------------------------------------------------------------

struct Hand {
    Design d;
    QUuid ground = QUuid::createUuid(), supply = QUuid::createUuid();

    Hand() {
        d.circuit.nets = {Net{.id = ground, .name = "GND", .given = true}, Net{.id = supply, .name = "VCC", .given = true}};
        d.rules = startingRules();
        d.rules.set({}, {{Rule::Clearance, 200 * um}, {Rule::HoleClearance, 250 * um}, {Rule::Edge, 300 * um}});
    }
    void edge(Point low, Point high, int sides = 4) { // in place of the one there is
        d.form = {};
        const Point corners[]{low, {high.x, low.y}, high, {low.x, high.y}};
        for (int i = 0; i < sides; ++i) {
            const Drawing line{QUuid::createUuid(), {Layer{LayerKind::Outline}, PrintLine{corners[i], corners[(i + 1) % 4], 100 * um}}};
            d.layout.drawings.put(line);
        }
        followForm(d);
    }
    QUuid part(const QUuid& net, Point where, double angle = 0.0, std::optional<Hole> hole = {}, Point size = {1 * mm, 1 * mm}) {
        Footprint f;
        f.name = QStringLiteral("F%1").arg(d.footprints.size());
        f.pads = {{.number = "1", .size = size, .hole = hole}};
        d.keep(f);
        const Component c{.id = QUuid::createUuid(), .reference = f.name, .footprint = f.name};
        d.circuit.components.append(c);
        d.circuit.nets[net == ground ? 0 : 1].pins.append({{}, c.id, "1"});
        const QUuid id = QUuid::createUuid();
        d.layout.placements.put({.id = id, .component = c.id, .place = {where, angle}});
        return id;
    }
    QUuid area(const QUuid& net, Contour outline, const std::function<void(CopperArea&)>& more = {}) {
        CopperArea a{.id = QUuid::createUuid(), .net = net, .outline = std::move(outline)};
        if (more) more(a);
        d.layout.areas.put(a);
        return a.id;
    }
    QUuid track(const QUuid& net, Point from, Point to, Length width = 200 * um) {
        const QUuid id = QUuid::createUuid();
        d.layout.tracks.put({.id = id, .net = net, .width = width, .from = from, .to = to});
        return id;
    }
    const Area& fill(const QUuid& area) {
        fillAll(d);
        return d.fillings.value(area)->copper;
    }
    std::vector<OpenLine> open() const {
        Continuity c;
        c.follow(d);
        for (const auto& [id, filling] : d.fillings.asKeyValueRange()) c.setCopper(id, filling->copper);
        return c.open();
    }
};

TEST(BoardCopper, KeepsItsDistancesAndJoinsItsPads) {
    Hand h;
    h.edge(at(0, 0), at(30, 20));
    h.part(h.ground, at(5, 5));
    h.part(h.supply, at(15, 5));
    h.part(h.ground, at(25, 5), 0.0, Hole{500 * um, 500 * um});
    const QUuid ground = h.area(h.ground, box(-2, -2, 40, 15));
    const Area copper = h.fill(ground);
    // The edge of the board, 0.3 mm away, and its own boundary to the nanometre.
    EXPECT_TRUE(copper.contains(at(0.301, 10)));
    EXPECT_FALSE(copper.contains(at(0.299, 10)));
    EXPECT_TRUE(copper.contains(at(12, 14.9999)));
    EXPECT_FALSE(copper.contains(at(12, 15.0001)));
    // The other net's pad, 0.2 mm; its own with spokes 0.3 mm wide over a gap of 0.3 mm.
    EXPECT_FALSE(copper.contains(at(15, 5.699)));
    EXPECT_TRUE(copper.contains(at(15, 5.702)));
    EXPECT_TRUE(copper.contains(at(5.65, 5)));
    EXPECT_TRUE(copper.contains(at(5.65, 5.14)));
    EXPECT_FALSE(copper.contains(at(5.65, 5.2)));
    EXPECT_TRUE(copper.contains(at(5.805, 5.4)));
    EXPECT_TRUE(h.d.fillings.value(ground)->weak.empty());
    EXPECT_TRUE(h.open().empty()); // the two pads of the ground are one
    // Asked for more than the rules do.
    h.d.layout.areas.edit(ground, [](CopperArea& a) { a.distance = 1 * mm, a.pads = PadJoin::Solid, a.holes = PadJoin::None; });
    const Area wider = h.fill(ground);
    EXPECT_FALSE(wider.contains(at(15, 6.499)));
    EXPECT_TRUE(wider.contains(at(15, 6.502)));
    EXPECT_TRUE(wider.contains(at(5, 5)));
    EXPECT_FALSE(wider.contains(at(25.5 + 0.999, 5)));
    EXPECT_TRUE(wider.contains(at(0.301, 10))) << "the edge is no net";
    EXPECT_EQ(h.open().size(), 1u);
}

TEST(BoardCopper, HigherOnesFirstAndAPieceInsideAnother) {
    Hand h;
    h.track(h.ground, at(1, 1), at(2, 1));
    h.track(h.supply, at(9, 9), at(11, 9));
    const QUuid ground = h.area(h.ground, box(0, 0, 20, 20)), supply = h.area(h.supply, box(5, 5, 15, 15));
    // The smaller one is seen, whichever was drawn first.
    EXPECT_TRUE(h.fill(supply).contains(at(5.01, 10)));
    EXPECT_FALSE(copperOn(h.d, ground).contains(at(4.81, 10)));
    EXPECT_TRUE(copperOn(h.d, ground).contains(at(4.798, 10)));
    EXPECT_FALSE(copperOn(h.d, ground).contains(at(10, 10)));
    // The other way round the supply has nothing left.
    h.d.layout.areas.edit(ground, [](CopperArea& a) { a.order = 1; });
    EXPECT_TRUE(h.fill(supply).empty());
    EXPECT_TRUE(copperOn(h.d, ground).contains(at(5, 10)));
    EXPECT_FALSE(copperOn(h.d, ground).contains(at(10, 9.2))) << "but the track of the supply is still there";
    // On another layer they have nothing to do with each other, and of one net they join.
    h.d.layout.areas.edit(supply, [](CopperArea& a) { a.layer = kBottom, a.smallestIsland = kEveryIsland; });
    EXPECT_TRUE(h.fill(supply).contains(at(5.01, 10)));
    h.d.layout.areas.edit(supply, [&](CopperArea& a) { a.layer = kTop, a.net = h.ground; });
    EXPECT_TRUE(h.fill(supply).contains(at(5.01, 10)));
    EXPECT_TRUE(copperOn(h.d, ground).contains(at(5.01, 10)));
}

TEST(BoardCopper, ATrackThroughAnAreaCutsItAndIslandsGoAsChosen) {
    Hand h;
    h.part(h.ground, at(3, 5));
    h.part(h.ground, at(17, 5));
    const QUuid area = h.area(h.ground, box(0, 0, 20, 10));
    h.fill(area);
    EXPECT_TRUE(h.open().empty());
    const QUuid cut = h.track(h.supply, at(10, -1), at(10, 11));
    Area copper = h.fill(area);
    EXPECT_FALSE(copper.contains(at(10.29, 5)));
    EXPECT_TRUE(copper.contains(at(10.31, 5)));
    EXPECT_EQ(h.open().size(), 1u) << "the two halves are not joined any more";
    // Without the pad there, that half is loose.
    const QUuid far = h.d.layout.placements.sorted()[0]->place.at.x > 10 * mm ? h.d.layout.placements.sorted()[0]->id : h.d.layout.placements.sorted()[1]->id;
    const Placement taken = *h.d.layout.placements.find(far);
    h.d.layout.placements.remove(far);
    EXPECT_FALSE(h.fill(area).contains(at(15, 5)));
    EXPECT_TRUE(copperOn(h.d, area).contains(at(6, 5)));
    h.d.layout.areas.edit(area, [](CopperArea& a) { a.smallestIsland = 9 * mm; }); // 97 square mm are left there
    EXPECT_TRUE(h.fill(area).contains(at(15, 5)));
    h.d.layout.areas.edit(area, [](CopperArea& a) { a.smallestIsland = 10 * mm; });
    EXPECT_FALSE(h.fill(area).contains(at(15, 5)));
    h.d.layout.areas.edit(area, [](CopperArea& a) { a.smallestIsland = kEveryIsland; });
    EXPECT_TRUE(h.fill(area).contains(at(15, 5)));
    h.d.layout.tracks.remove(cut);
    h.d.layout.placements.put(taken);
    h.fill(area);
    EXPECT_TRUE(h.open().empty());
}

TEST(BoardCopper, PadsCutOffAreOpenAndWeakOnesAreTold) {
    Hand h;
    const QUuid pad = h.part(h.ground, at(10, 10));
    h.part(h.ground, at(3, 3));
    const QUuid area = h.area(h.ground, box(0, 0, 20, 20));
    // One spoke after the other is cut by a track of another net.
    const Point way[]{at(1.1, 0), at(0, 1.1), at(-1.1, 0), at(0, -1.1)};
    for (int cut = 0; cut < 4; ++cut) {
        const Point across = planar::turned(way[cut], 90) ;
        const Point half{across.x * 4 / 11, across.y * 4 / 11};
        h.track(h.supply, at(10, 10) + way[cut] - half, at(10, 10) + way[cut] + half, 150 * um);
        h.fill(area);
        const auto& weak = h.d.fillings.value(area)->weak;
        const int left = 3 - cut;
        ASSERT_EQ(weak.size(), left < 2 ? 1u : 0u) << left;
        if (left < 2) {
            EXPECT_EQ(weak[0], (WeakPad{{Piece::Kind::Pad, pad, 0}, at(10, 10), left}));
        }
        EXPECT_EQ(h.open().size(), left == 0 ? 1u : 0u) << left;
    }
    h.d.layout.areas.edit(area, [](CopperArea& a) { a.fewestSpokes = 0; });
    h.fill(area);
    EXPECT_TRUE(h.d.fillings.value(area)->weak.empty());
    // Turned with its pad, spokes go past the tracks again.
    h.d.layout.areas.edit(area, [](CopperArea& a) { a.fewestSpokes = 4; });
    h.d.layout.placements.edit(pad, [](Placement& p) { p.place.angle = 45; });
    h.fill(area);
    EXPECT_TRUE(h.d.fillings.value(area)->weak.empty());
    EXPECT_TRUE(h.open().empty());
}

TEST(BoardCopper, FollowsTheEdgeAndWhatIsCutOut) {
    Hand h;
    h.edge(at(0, 0), at(30, 20));
    const QUuid area = h.area({}, {}, [](CopperArea& a) { a.fromEdge = 1 * mm, a.cuts = {box(10, 5, 15, 9)}; });
    Area copper = h.fill(area);
    EXPECT_TRUE(copper.contains(at(1.0001, 10)));
    EXPECT_FALSE(copper.contains(at(0.9999, 10)));
    EXPECT_FALSE(copper.contains(at(12, 7)));
    EXPECT_TRUE(copper.contains(at(9.9999, 7)));
    h.edge(at(-10, 0), at(30, 20)); // another board
    copper = h.fill(area);
    EXPECT_TRUE(copper.contains(at(-8.9999, 10)));
    EXPECT_TRUE(copper.contains(at(0.5, 10)));
    EXPECT_FALSE(copper.contains(at(12, 7)));
    h.edge(at(-10, 0), at(30, 20), 3);
    EXPECT_TRUE(h.fill(area).empty()) << "nobody knows where the board is";
}

TEST(BoardCopper, ArcsInOutlinesAndTwoCorners) {
    Contour circle{at(-5, 0), at(5, 0)};
    circle.bends = {{0, at(0, -5)}, {1, at(0, 5)}};
    const Area disc = areaOf(circle);
    EXPECT_NEAR(disc.area() / 1e12, 25 * 3.14159265, 0.02);
    for (int degrees = 0; degrees < 360; degrees += 7) {
        EXPECT_TRUE(disc.contains(planar::turned(at(4.999, 0), degrees)));
        EXPECT_FALSE(disc.contains(planar::turned(at(5.001, 0), degrees)));
    }
    Contour one = box(0, 0, 10, 10);
    one.bends[1] = at(8, 5); // inwards
    EXPECT_FALSE(areaOf(one).contains(at(8.1, 5)));
    EXPECT_TRUE(areaOf(one).contains(at(7.99, 5)));
    EXPECT_TRUE(areaOf(one).contains(at(9.9, 9.98)));
}

// --- boards made at random ------------------------------------------------------------------------------

struct Random {
    std::mt19937 rng;
    QRandomGenerator ids;
    explicit Random(unsigned seed) : rng(seed), ids(seed) {}
    int below(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }
    bool one(int in) { return below(in) == 0; }
    Point place() { return {below(241) * 50 * um, below(241) * 50 * um}; } // on 12 mm square
};

struct Crowd { // much on little room, so that much is in the way
    Random& r;
    Design d;
    std::optional<Length> edge; // of the board, a square this far outside the places; with a round hole

    QUuid net() { return r.one(9) ? QUuid() : d.circuit.nets[r.below(3)].id; }
    Layer layer() { return copperLayers(d.layout.stack)[r.below(static_cast<int>(d.layout.stack.copper.size()))]; }
    Track track() {
        const Point from = r.place();
        Track t{.id = idOf(r.ids), .net = net(), .layer = layer(), .width = 50 * um * (2 + r.below(6)), .from = from,
                .to = from + Point{(r.below(81) - 40) * 50 * um, (r.below(81) - 40) * 50 * um}};
        if (r.one(6)) t.over = t.from + Point{(r.below(40) - 20) * 50 * um, 1 * mm};
        if (!isOnBoard(t)) t.over.reset();
        return t;
    }
    Via via() { return {.id = idOf(r.ids), .net = net(), .at = r.place(), .size = 50 * um * (8 + r.below(8)), .hole = 100 * um * (2 + r.below(2))}; }
    Placement place(const QUuid& component) { return {.id = idOf(r.ids), .component = component, .place = {r.place(), 15.0 * r.below(24), r.one(3)}}; }
    KeepOut keepOut() {
        const Point p = r.place();
        KeepOut k{.id = idOf(r.ids), .outline = {p, p + at(2, 0), p + at(1, 2)}, .areas = !r.one(4)};
        if (r.one(2)) k.layers = {layer()};
        return k;
    }
    CopperArea area() {
        CopperArea a{.id = idOf(r.ids), .net = net(), .layer = layer()};
        shape(a);
        a.distance = r.one(2) ? 0 : 50 * um * r.below(8);
        a.narrowest = 50 * um * (1 + r.below(r.one(2) ? 24 : 6));
        a.pads = PadJoin(r.below(3)), a.holes = PadJoin(r.below(3)), a.vias = PadJoin(r.below(3));
        a.spokes = 1 + r.below(5), a.spokeWidth = 50 * um * (3 + r.below(4)), a.spokeGap = 50 * um * (2 + r.below(5)), a.spokeAngle = 15.0 * r.below(24);
        a.fewestSpokes = r.below(a.spokes + 1);
        a.smallestIsland = r.one(3) ? 0 : r.one(2) ? kEveryIsland : 1 * mm;
        a.order = r.below(3);
        return a;
    }
    void shape(CopperArea& a) {
        a.fromEdge.reset();
        a.cuts.clear();
        if (edge && r.one(4)) {
            a.outline = {};
            a.fromEdge = 100 * um * r.below(8);
        } else {
            const Point low = r.place(), high = low + Point{(20 + r.below(200)) * 50 * um, (20 + r.below(200)) * 50 * um};
            a.outline = {low, {high.x, low.y}, high, {low.x, high.y}};
            if (r.one(2)) a.outline[2] = a.outline[2] + Point{-(high.x - low.x) / 3, (high.y - low.y) / 4};
            if (r.one(3)) a.outline.bends[3] = Point{low.x + 500 * um, (low.y + high.y) / 2};
        }
        if (r.one(3)) {
            const Point p = r.place();
            a.cuts << Contour{p, p + at(1.5, 0.2), p + at(1, 2)};
        }
    }
    void outline() {
        d.form = {};
        edge = r.one(4) ? std::nullopt : std::optional<Length>(100 * um * r.below(30));
        if (edge) {
            const Point low{-*edge, -*edge}, high{12 * mm + *edge, 12 * mm + *edge}, corners[]{low, {high.x, low.y}, high, {low.x, high.y}};
            for (int i = 0; i < 4; ++i) {
                d.layout.drawings.put({idOf(r.ids), {Layer{LayerKind::Outline}, PrintLine{corners[i], corners[(i + 1) % 4], 100 * um}}});
            }
            d.layout.drawings.put({idOf(r.ids), {Layer{LayerKind::Outline}, PrintArc{at(6, 6), kHole, 100 * um}}});
        }
        followForm(d);
    }
    static constexpr Length kHole = 700 * um;

    explicit Crowd(Random& random) : r(random) {
        Footprint small = bench::twoPads(), holes;
        small.pads[1].shape = PadShape::Rounded;
        small.pads[1].corner = 200 * um;
        holes.name = "HOLES";
        holes.pads = {{.number = "1", .shape = PadShape::Circle, .at = {-1 * mm, 0}, .size = {1 * mm, 1 * mm}, .hole = Hole{500 * um, 500 * um}},
                      {.number = "2", .shape = PadShape::Obround, .at = {1 * mm, 0}, .size = {1 * mm, 1500 * um}, .hole = Hole{500 * um, 500 * um}},
                      {.number = "", .shape = PadShape::Circle, .at = {0, 1 * mm}, .size = {600 * um, 600 * um}, .hole = Hole{600 * um, 600 * um, false}}};
        d.keep(small);
        d.keep(holes);
        d.layout.stack = stackOf(1 + r.below(4));
        for (int i = 0; i < 3; ++i) {
            d.circuit.nets.append({.id = idOf(r.ids), .name = QStringLiteral("NET%1").arg(i), .given = true});
            d.circuit.classes.assigned[d.circuit.nets.back().id] = QStringList{"signal", "supply", "fast"}[i];
        }
        rules();
        for (int i = 2 + r.below(4); i-- > 0;) {
            const Component c{.id = idOf(r.ids), .reference = QStringLiteral("X%1").arg(i), .footprint = r.one(2) ? "0603" : "HOLES"};
            d.circuit.components.append(c);
            for (const char* pin : {"1", "2"}) d.circuit.nets[r.below(3)].pins.append({{}, c.id, pin});
            d.layout.placements.put(place(c.id));
        }
        for (int i = 4 + r.below(8); i-- > 0;) d.layout.tracks.put(track());
        for (int i = r.below(6); i-- > 0;) d.layout.vias.put(via());
        for (int i = r.below(3); i-- > 0;) d.layout.keepOuts.put(keepOut());
        for (int i = r.below(3); i-- > 0;) {
            const Point p = r.place();
            d.layout.drawings.put({idOf(r.ids), {layer(), PrintLine{p, p + at(1, 0), 200 * um}}});
        }
        outline();
        for (int i = 1 + r.below(4); i-- > 0;) d.layout.areas.put(area());
    }
    void rules() {
        d.rules = startingRules();
        for (Rule rule : {Rule::Clearance, Rule::HoleClearance, Rule::Edge}) {
            if (!r.one(4)) d.rules.set({}, {{rule, 50 * um * (1 + r.below(6))}});
        }
        if (r.one(2)) d.rules.set({QStringLiteral("supply"), r.one(2) ? QStringLiteral("fast") : QString(), {}},
                                  {{Rule::Clearance, 50 * um * (1 + r.below(10))}});
    }
    template <class T> QUuid any(const SharedMap<T>& map) {
        return map.isEmpty() ? QUuid() : map.sorted()[static_cast<std::size_t>(r.below(static_cast<int>(map.size())))]->id;
    }
    void change() {
        Layout& l = d.layout;
        switch (r.below(16)) {
        case 0: l.tracks.put(track()); break;
        case 1: l.tracks.remove(any(l.tracks)); break;
        case 2: l.vias.put(via()); break;
        case 3: l.vias.remove(any(l.vias)); break;
        case 4: case 5: if (const QUuid id = any(l.placements); !id.isNull()) l.placements.edit(id, [&](Placement& p) { p.place = place({}).place; }); break;
        case 6: l.keepOuts.put(keepOut()); break;
        case 7: l.keepOuts.remove(any(l.keepOuts)); break;
        case 8: outline(); break;
        case 9: rules(); break;
        case 10: l.areas.put(area()); break;
        case 11: if (l.areas.size() > 1) l.areas.remove(any(l.areas)); break;
        case 12: l.areas.edit(any(l.areas), [&](CopperArea& a) { const QUuid id = a.id; a = area(); a.id = id; }); break;
        case 13: l.areas.edit(any(l.areas), [&](CopperArea& a) { shape(a); }); break;
        case 14: l.stack = stackOf(1 + r.below(4)); break;
        case 15: d.circuit.nets[0].pins.swap(d.circuit.nets[1].pins); break;
        }
    }
};

// The same as the fill, one place at a time: how much room a place has to everything, straight from what is on the board.
struct Slow {
    const Crowd& crowd;
    const Design& d = crowd.d;
    const CopperArea& area;
    struct Thing {
        planar::Shape shape;
        Length distance;
        bool isSpoked = false; // round these it is not said here what is copper
    };
    std::vector<Thing> things;
    std::vector<planar::Shape> own;

    static double inside(const Area& a, Point p) { // how far from its edge; below zero: outside of it
        double least = 1e18;
        for (const planar::Ring& ring : a.rings()) {
            for (std::size_t i = 0; i < ring.size(); ++i) {
                least = std::min(least, planar::distance(planar::Line{ring[i], ring[(i + 1) % ring.size()], 0}, planar::Circle{p, 0}).nm);
            }
        }
        return a.empty() ? -1e18 : a.contains(p) ? least : -least;
    }
    double onBoard(Point p) const {
        if (!crowd.edge) return 1e18;
        const Length low = -*crowd.edge, high = 12 * mm + *crowd.edge;
        return static_cast<double>(std::min({p.x - low, high - p.x, p.y - low, high - p.y}));
    }
    struct Drawn {
        const CopperArea* area;
        Area outline;
        std::vector<Area> cuts;
    };
    static Drawn drawnOf(const CopperArea& a) {
        Drawn out{&a, areaOf(a.outline), {}};
        for (const Contour& cut : a.cuts) out.cuts.push_back(areaOf(cut));
        return out;
    }
    double within(const Drawn& a, Point p) const {
        double room = a.area->fromEdge
                          ? (crowd.edge ? onBoard(p) - static_cast<double>(*a.area->fromEdge) : -1e18)
                          : std::min(onBoard(p), inside(a.outline, p));
        for (const Area& cut : a.cuts) room = std::min(room, -inside(cut, p));
        return room;
    }
    Drawn mine;
    std::vector<std::pair<Drawn, Length>> higher;
    double edge = 0.0;

    Slow(const Crowd& c, const CopperArea& a) : crowd(c), area(a), mine(drawnOf(a)) {
        const RuleLookup rules(d.rules, d.circuit);
        const Parts parts(d);
        const auto limit = [&](Rule rule, const QUuid& net) { const auto l = rules.find(rule, a.layer, a.net, net); return l ? l->value : 0; };
        const auto copper = [&](const planar::Shape& shape, const QUuid& net, PadJoin join) {
            if (a.net.isNull() || net != a.net) {
                things.push_back({shape, std::max({limit(Rule::Clearance, net), a.distance, Length(1)})});
                return;
            }
            own.push_back(shape);
            if (join == PadJoin::None) things.push_back({shape, std::max(limit(Rule::Clearance, net), a.distance)});
            if (join == PadJoin::Spokes) things.push_back({shape, a.spokeGap, true});
        };
        const auto hole = [&](const planar::Shape& shape, const QUuid& net, bool plated) {
            if (a.net.isNull() || net != a.net || !plated) things.push_back({shape, std::max(limit(Rule::HoleClearance, net), a.distance)});
        };
        if (c.edge) hole(planar::Circle{at(6, 6), Crowd::kHole}, {}, false);
        for (const Track& t : d.layout.tracks) {
            if (t.layer == a.layer) copper(copperOf(t), t.net, PadJoin::Solid);
        }
        for (const Via& v : d.layout.vias) {
            copper(planar::Circle{v.at, v.size / 2}, v.net, a.vias);
            hole(planar::Circle{v.at, v.hole / 2}, v.net, true);
        }
        for (const Drawing& drawn : d.layout.drawings) {
            if (drawn.print.layer == a.layer) copper(areaOf(drawn.print), {}, PadJoin::Solid);
        }
        for (const Placement& p : d.layout.placements) {
            for (const PlacedPad& placed : parts.pads(p)) {
                const Pad& pad = placed.pad;
                const bool onLayer = pad.hole || copperIndex(d.layout.stack, {LayerKind::Copper, pad.bottom}) == copperIndex(d.layout.stack, a.layer);
                Pad full = pad;
                full.hole.reset();
                if (onLayer && !copperOf(pad).empty()) copper(copperOf(full), placed.net, pad.hole ? a.holes : a.pads);
                if (pad.hole) hole(planar::Circle{pad.at, pad.hole->width / 2}, placed.net, pad.hole->plated);
            }
        }
        for (const KeepOut& k : d.layout.keepOuts) {
            if (k.areas && (k.layers.isEmpty() || k.layers.contains(a.layer))) things.push_back({areaOf(Contour(k.outline)), 0});
        }
        for (const CopperArea& o : d.layout.areas) {
            if (o.id == a.id || o.layer != a.layer || (o.net == a.net && !a.net.isNull())) continue;
            const double size = boundaryOf(o, boardOf(d)).area(), own2 = boundaryOf(a, boardOf(d)).area();
            if (o.order > a.order || (o.order == a.order && (size < own2 || (size == own2 && o.id < a.id)))) {
                higher.emplace_back(drawnOf(o), std::max({limit(Rule::Clearance, o.net), a.distance, o.distance, Length(1)}));
            }
        }
        if (const auto l = rules.find(Rule::Edge, a.layer, a.net)) edge = static_cast<double>(l->value);
    }
    // How much further it is from everything than it has to be. Nothing within the gap round a pad with spokes.
    std::optional<double> room(Point p, bool spokes) const {
        double least = std::min(within(mine, p), onBoard(p) - edge);
        for (const Thing& t : things) {
            const double away = planar::distance(t.shape, planar::Circle{p, 0}).nm - static_cast<double>(t.distance);
            if (!t.isSpoked) {
                least = std::min(least, away);
            } else if (spokes && away < 2.0 * static_cast<double>(area.narrowest) + 3000.0) {
                return {};
            }
        }
        for (const auto& [other, distance] : higher) least = std::min(least, -within(other, p) - static_cast<double>(distance));
        return least;
    }
};

TEST(BoardCopper, KeepsAwayFromWhatTheOutlineHas) {
    Hand h;
    h.d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Outline}, PrintArc{at(5, 5), 1 * mm, 0}}});
    h.d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Outline}, PrintArea{{at(10, 3), at(14, 3), at(14, 6), at(10, 6)}}}});
    h.edge({0, 0}, at(20, 10));
    ASSERT_EQ(h.d.form.shape->holes.size(), 1);
    const QUuid id = h.area(h.ground, {}, [](CopperArea& a) { a.fromEdge = 0; a.smallestIsland = kEveryIsland; });
    const planar::Shape hole = planar::Circle{at(5, 5), 1 * mm}, cut = Area::rectangle(at(10, 3), at(14, 6));
    const auto away = [&](const Design& d, const planar::Shape& from) { return planar::distance(planar::Shape(copperOn(d, id)), from).nm; };
    fillAll(h.d);
    EXPECT_NEAR(away(h.d, hole), 250e3, 1500);
    EXPECT_NEAR(away(h.d, cut), 300e3, 1500);

    Design without = h.d; // even then nothing is over the hole or the cut-out
    without.rules.set({}, {}, {Rule::HoleClearance, Rule::Edge});
    fillAll(without);
    EXPECT_NEAR(away(without, planar::Circle{at(5, 5), 1 * mm - 2000}), 2000, 1500);
    EXPECT_FALSE(copperOn(without, id).contains(at(5, 5)));
    EXPECT_FALSE(copperOn(without, id).contains(at(12, 4.5)));

    // A change of the sketch is one of the copper too.
    BoardDocument document("Test", h.d);
    document.copper().fill();
    EXPECT_TRUE(document.copper().isReady());
    QString why;
    ASSERT_TRUE(changeHoles(document, {{document.design().form.shape->holes[0].id, {.size = 3 * mm}}}, &why)) << why.toStdString();
    document.copper().look();
    EXPECT_EQ(document.copper().stateOf(id), CopperFill::State::OutOfDate);
    document.copper().fill();
    EXPECT_NEAR(away(document.design(), planar::Circle{at(5, 5), 1500 * um}), 250e3, 1500);
}

TEST(BoardCopper, RandomBoardsAsWorkedOutPlaceByPlace) {
    int copper = 0, none = 0, tried = 0;
    for (unsigned seed = 0; seed < 60; ++seed) {
        Random r(seed);
        Crowd crowd(r);
        // With all its islands: which of them go is asked below.
        const auto ids = crowd.d.layout.areas.sorted();
        std::vector<QUuid> all;
        for (const CopperArea* a : ids) all.push_back(a->id);
        for (const QUuid& id : all) crowd.d.layout.areas.edit(id, [](CopperArea& a) { a.smallestIsland = kEveryIsland; });
        fillAll(crowd.d);
        Check check;
        check.follow(crowd.d);
        for (const QUuid& id : all) check.setCopper(id, copperOn(crowd.d, id));
        for (const QUuid& id : all) {
            const CopperArea& area = *crowd.d.layout.areas.find(id);
            SCOPED_TRACE(testing::Message() << "seed " << seed << " area " << id.toString().toStdString());
            const Area found = copperOn(crowd.d, id);
            const auto wrong = check.at(id); // to the nanometre, and the areas with each other
            for (const Breach& b : wrong) ADD_FAILURE() << (b.rule ? keyOf(*b.rule) : "") << ": " << b.found.nm << " nm of " << b.limit
                                                        << " at " << b.found.first.x << " " << b.found.first.y;
            if (copperIndex(crowd.d.layout.stack, area.layer) < 0) {
                EXPECT_TRUE(found.empty());
                continue;
            }
            const Slow slow(crowd, area);
            const auto half = static_cast<double>(area.narrowest) / 2.0;
            for (int i = 0; i < 250; ++i) {
                const Point p{static_cast<Length>(r.rng() % (14 * mm)) - mm, static_cast<Length>(r.rng() % (14 * mm)) - mm};
                ++tried;
                if (found.contains(p)) {
                    ++copper;
                    EXPECT_GE(*slow.room(p, false), -600.0) << p.x << " " << p.y; // arcs here have other corners than there
                } else if (const auto room = slow.room(p, true); room && *room > 0.0) {
                    ++none; // there is room for the place, so no round spot as wide as the copper has to be may lie round it
                    EXPECT_LE(*room, half + 1600.0) << p.x << " " << p.y;
                    for (int angle = 0; angle < 360; angle += 30) {
                        const auto there = slow.room(p + planar::turned({std::max<Length>(0, area.narrowest / 2 - 1600), 0}, angle), true);
                        EXPECT_LE(there.value_or(0.0), half + 1600.0) << p.x << " " << p.y;
                    }
                }
            }
        }
    }
    EXPECT_GT(copper, tried / 10);
    EXPECT_GT(none, 50) << "of " << tried << ", " << copper << " with copper";
}

TEST(BoardCopper, LooseIslandsAreThoseThatTouchNothingOfTheNet) {
    int gone = 0, kept = 0;
    for (unsigned seed = 100; seed < 160; ++seed) {
        Random r(seed);
        Crowd crowd(r);
        Design every = crowd.d, some = crowd.d;
        for (const CopperArea* a : crowd.d.layout.areas.sorted()) {
            every.layout.areas.edit(a->id, [](CopperArea& area) { area.smallestIsland = kEveryIsland; });
            some.layout.areas.edit(a->id, [&](CopperArea& area) { area.smallestIsland = seed % 2 ? 0 : 1 * mm; });
        }
        fillAll(every);
        fillAll(some);
        for (const CopperArea* a : crowd.d.layout.areas.sorted()) {
            const Slow slow(crowd, *a);
            const planar::Pieces pieces(copperOn(every, a->id));
            std::vector<char> stays;
            for (std::size_t i = 0; i < pieces.all().size(); ++i) {
                std::vector<char> one(pieces.all().size(), 0);
                one[i] = 1;
                const Area piece = pieces.only(one);
                EXPECT_NEAR(piece.area(), pieces.all()[i].size, 1.0);
                stays.push_back(a->net.isNull() || (seed % 2 == 0 && piece.area() >= 1e12) ||
                                std::ranges::any_of(slow.own, [&](const planar::Shape& s) { return planar::distance(s, piece).nm <= 0.0; }));
                ++(stays.back() ? kept : gone);
            }
            EXPECT_EQ(copperOn(some, a->id), pieces.only(stays)) << seed;
        }
    }
    EXPECT_GT(gone, 20);
    EXPECT_GT(kept, 60);
}

bool operator==(const Filling& a, const Filling& b) {
    return a.net == b.net && a.layer == b.layer && a.copper == b.copper && a.from == b.from && a.weak == b.weak;
}

TEST(BoardCopper, RandomChangesAsFilledFromNothing) {
    int again = 0, left = 0;
    for (unsigned seed = 200; seed < 208; ++seed) {
        Random r(seed);
        Crowd crowd(r);
        Filler filler;
        for (int step = 0; step < 30; ++step) {
            for (int i = r.below(3); i >= 0; --i) crowd.change();
            ASSERT_TRUE(filler.follow(crowd.d));
            Fillings fresh;
            ASSERT_TRUE(filler.fill(fresh, nullptr, 1 + step % 4));
            again += static_cast<int>(fresh.size());
            left += static_cast<int>(crowd.d.layout.areas.size() - fresh.size());
            for (const auto& [id, filling] : fresh.asKeyValueRange()) crowd.d.fillings.insert(id, filling);
            Design whole = crowd.d;
            whole.fillings = {};
            fillAll(whole);
            for (const CopperArea& a : crowd.d.layout.areas) {
                ASSERT_TRUE(*crowd.d.fillings.value(a.id) == *whole.fillings.value(a.id)) << "seed " << seed << " step " << step;
            }
        }
    }
    EXPECT_GT(again, 150);
    EXPECT_GT(left, 100) << "what is not touched by a change is not filled again";
}

TEST(BoardCopper, AFillThatIsStoppedGoesOnWhereItWas) {
    Random r(300);
    Crowd crowd(r);
    Filler filler;
    std::atomic_bool stop = true;
    Fillings fresh;
    EXPECT_FALSE(filler.follow(crowd.d, &stop));
    stop = false;
    EXPECT_TRUE(filler.follow(crowd.d, &stop));
    stop = true;
    EXPECT_FALSE(filler.fill(fresh, &stop));
    EXPECT_TRUE(fresh.isEmpty());
    for (int step = 0; step < 60; ++step) { // stopped somewhere in the middle by another thread
        crowd.change();
        stop = false;
        std::thread other([&] {
            std::this_thread::sleep_for(std::chrono::microseconds(150 * (step % 20)));
            stop = true;
        });
        if (filler.follow(crowd.d, &stop)) filler.fill(fresh, &stop, 2);
        other.join();
    }
    ASSERT_TRUE(filler.follow(crowd.d));
    fresh = {};
    ASSERT_TRUE(filler.fill(fresh));
    fillAll(crowd.d);
    for (const auto& [id, filling] : fresh.asKeyValueRange()) EXPECT_TRUE(*filling == *crowd.d.fillings.value(id));
}

// --- in an open document --------------------------------------------------------------------------------

Design dressed(int parts = 28) {
    Design d = bench::boardOf(parts);
    bench::route(d, 1);
    bench::dress(d);
    CopperArea top = *d.layout.areas.begin();
    top.id = QUuid(QStringLiteral("{0a0a0a0a-0000-0000-0000-000000000001}"));
    top.layer = kTop;
    top.outline = {};
    top.fromEdge = 1 * mm;
    d.layout.areas.put(top);
    const auto tracks = d.layout.tracks;
    for (const Track* t : tracks.sorted()) { // its net is left to the areas, but for the vias beside the pads
        const Point way = t->to - t->from;
        if (t->net == top.net && std::hypot(static_cast<double>(way.x), static_cast<double>(way.y)) > 1.5e6) d.layout.tracks.remove(t->id);
    }
    return d;
}
bool wait(const std::function<bool()>& until) {
    bench::needFonts(); // an application, whose loop brings the results
    QElapsedTimer clock;
    clock.start();
    while (!until() && clock.elapsed() < 20'000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return until();
}
void addTrack(BoardDocument& document, double x, double y) {
    const QUuid net = document.circuit().nets.back().id;
    ASSERT_TRUE(document.transact("Track", [&](Design& d) {
        d.layout.tracks.put({.id = QUuid::createUuid(), .net = net, .layer = kBottom, .from = at(x, y), .to = at(x + 5, y + 3)});
        return true;
    }));
}

TEST(BoardCopper, InTheBackgroundAsAtOnce) {
    BoardDocument background("A", dressed()), once("B", background.design());
    background.copper().setMode(CopperFill::Mode::Fill);
    EXPECT_TRUE(background.copper().isBusy());
    EXPECT_FALSE(background.copper().isReady());
    std::mt19937 rng(5);
    for (int i = 0; i < 12; ++i) {
        const double x = static_cast<double>(rng() % 40), y = static_cast<double>(rng() % 40);
        addTrack(background, x, y); // more of them before the last fill is ready
        for (int events = static_cast<int>(rng() % 4); events-- > 0;) QCoreApplication::processEvents();
        if (i % 4 != 3) continue;
        ASSERT_TRUE(wait([&] { return background.copper().isReady(); }));
        EXPECT_FALSE(background.copper().isBusy());
        once.transact("Same", [&](Design& d) { d.layout.tracks = background.design().layout.tracks; return true; });
        once.copper().fill();
        ASSERT_TRUE(once.copper().isReady());
        for (const CopperArea& a : once.design().layout.areas) {
            EXPECT_TRUE(*background.design().fillings.value(a.id) == *once.design().fillings.value(a.id));
            EXPECT_EQ(background.copper().stateOf(a.id), CopperFill::State::Filled);
        }
        EXPECT_EQ(background.continuity().open(), once.continuity().open());
    }
}

TEST(BoardCopper, ClosedOrChangedInTheMiddleOfAFill) {
    const Design start = dressed(70);
    for (int i = 0; i < 12; ++i) {
        auto document = std::make_unique<BoardDocument>("Board", start);
        document->copper().setMode(CopperFill::Mode::Fill);
        QCoreApplication::processEvents(); // it has begun
        std::this_thread::sleep_for(std::chrono::milliseconds(3 * i));
        if (i % 3 == 1) addTrack(*document, 5, i);
        if (i % 3 == 2) document->undo();
        document.reset();
        QCoreApplication::processEvents(); // what it had to say comes too late
    }
    // The copper of before stays until there is newer copper, and while something is dragged.
    BoardDocument document("Board", start);
    document.copper().setMode(CopperFill::Mode::Fill);
    ASSERT_TRUE(wait([&] { return document.copper().isReady(); }));
    const QUuid area = document.design().layout.areas.begin()->id;
    const auto before = document.design().fillings.value(area);
    const QUuid part = document.design().layout.placements.begin()->id;
    for (int i = 0; i < 5; ++i) {
        document.preview([&](Design& d) { d.layout.placements.edit(part, [&](Placement& p) { p.place.at = p.place.at + at(0.2 * i, 0); }); });
        for (int k = 0; k < 10; ++k) QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
        EXPECT_EQ(document.design().fillings.value(area), before);
    }
    document.endPreview("Move");
    EXPECT_EQ(document.copper().fillingOf(area), before.get());
    ASSERT_TRUE(wait([&] { return document.copper().isReady(); }));
    Design whole = document.design();
    whole.fillings = {};
    fillAll(whole);
    for (const auto& [id, filling] : whole.fillings.asKeyValueRange()) EXPECT_TRUE(*filling == *document.design().fillings.value(id));
}

TEST(BoardCopper, OutOfDateUntilItIsFilledAndAfterUndo) {
    BoardDocument document("Board", dressed());
    CopperFill& copper = document.copper();
    using State = CopperFill::State;
    const QUuid bottom = document.design().layout.areas.sorted().back()->layer == kBottom ? document.design().layout.areas.sorted().back()->id
                                                                                          : document.design().layout.areas.sorted().front()->id;
    EXPECT_EQ(copper.stateOf(bottom), State::NotFilled);
    EXPECT_FALSE(copper.whyNotReady().isEmpty());
    const std::size_t openBefore = document.continuity().open().size();
    copper.fill();
    EXPECT_EQ(copper.stateOf(bottom), State::Filled);
    EXPECT_TRUE(copper.whyNotReady().isEmpty());
    EXPECT_LT(document.continuity().open().size(), openBefore) << "areas close connections";
    EXPECT_EQ(document.undoLabel(), QString()) << "filling is no step";

    const auto open = document.continuity().open();
    addTrack(document, 11, 11);
    copper.look();
    EXPECT_EQ(copper.stateOf(bottom), State::OutOfDate);
    for (const CopperArea& a : document.design().layout.areas) {
        if (a.id != bottom) EXPECT_EQ(copper.stateOf(a.id), State::Filled) << "the track is on the other side";
    }
    EXPECT_FALSE(copper.whyNotReady().isEmpty());
    EXPECT_GE(copper.provenOpen().size(), open.size());
    document.undo();
    copper.look();
    EXPECT_EQ(copper.stateOf(bottom), State::Filled) << "it is as it was, and so is the copper";
    EXPECT_EQ(document.continuity().open(), open);
    document.redo();
    copper.fill();
    EXPECT_EQ(copper.stateOf(bottom), State::Filled);
    // Another layer: the old copper is nobody's any more.
    document.transact("Layer", [&](Design& d) { d.layout.areas.edit(bottom, [](CopperArea& a) { a.layer = kTop; }); return true; });
    EXPECT_EQ(copper.stateOf(bottom), State::NotFilled);
    document.transact("Remove", [&](Design& d) { d.layout.areas.remove(bottom); return true; });
    copper.fill();
    EXPECT_FALSE(document.design().fillings.contains(bottom));
    document.undo();
    copper.fill();
    EXPECT_EQ(copper.stateOf(bottom), State::Filled);
}

TEST(BoardCopper, FilesNeverHoldWhatIsOutOfDate) {
    QTemporaryDir folder;
    const QString path = folder.filePath("a.blpcb");
    BoardDocument document("Board", dressed());
    // Without the copper, it says so when opened.
    ASSERT_TRUE(saveDesign(document.copper().forFile(), path));
    EXPECT_TRUE(loadDesign(path).design.fillings.isEmpty());
    document.copper().fill();
    ASSERT_TRUE(saveDesign(document.copper().forFile(), path));
    LoadedDesign loaded = loadDesign(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    ASSERT_EQ(loaded.design.fillings.size(), 2);
    for (const auto& [id, filling] : loaded.design.fillings.asKeyValueRange()) EXPECT_TRUE(*filling == *document.design().fillings.value(id));
    BoardDocument opened("Again", loaded.design);
    EXPECT_EQ(opened.copper().stateOf(opened.design().layout.areas.begin()->id), CopperFill::State::OutOfDate) << "until somebody has looked";
    opened.copper().look();
    EXPECT_TRUE(opened.copper().isReady());
    EXPECT_EQ(opened.continuity().open(), document.continuity().open());

    // Changed since: only what is still right goes into the file.
    addTrack(document, 11, 11);
    Design kept = document.copper().forFile();
    EXPECT_EQ(kept.fillings.size(), 1);
    EXPECT_EQ(document.copper().forRecovery().fillings.size(), 1);
    // Somebody else changed the file behind its back: the copper in it is known to be from before.
    Design changed = document.design(); // with the old copper
    ASSERT_TRUE(saveDesign(changed, path));
    BoardDocument fooled("Board", loadDesign(path).design);
    fooled.copper().look();
    EXPECT_FALSE(fooled.copper().isReady());
    // When it fills by itself, saving waits for that.
    document.copper().setMode(CopperFill::Mode::Fill);
    kept = document.copper().forFile();
    EXPECT_EQ(kept.fillings.size(), 2);
    EXPECT_TRUE(document.copper().isReady());
    // As text there is no copper, and with rubbish in the file there is none either.
    ASSERT_TRUE(saveDesign(kept, path, nullptr, {}, true));
    EXPECT_TRUE(loadDesign(path).ok);
    EXPECT_TRUE(loadDesign(path).design.fillings.isEmpty());
}

TEST(BoardCopper, AreasInFiles) {
    Random r(400);
    Crowd crowd(r);
    for (int i = 0; i < 40; ++i) crowd.d.layout.areas.put(crowd.area());
    EXPECT_EQ(layoutFrom(toJson(crowd.d.layout)), crowd.d.layout);
    const auto refuses = [&](const std::function<void(nlohmann::json&)>& spoil) {
        Layout one;
        CopperArea a{.id = QUuid::createUuid(), .outline = box(0, 0, 5, 5)};
        a.outline.bends[1] = at(6, 2);
        one.areas.put(a);
        nlohmann::json j = toJson(one);
        spoil(j["areas"][0]);
        EXPECT_THROW(layoutFrom(j), std::runtime_error) << j["areas"][0].dump();
    };
    refuses([](auto& a) { a.erase("outline"); });
    refuses([](auto& a) { a["outline"] = nlohmann::json::array({{0, 0}, {1, 1}}); });
    refuses([](auto& a) { a["outline"][1].erase("over"); });
    refuses([](auto& a) { a["outline"][1]["at"] = {-600, 700}; a["outline"][1]["over"] = {600, 700}; a["outline"][2] = {700, 600}; });
    refuses([](auto& a) { a["holes"] = "maybe"; });
    refuses([](auto& a) { a["spokes"]["count"] = 0; });
    refuses([](auto& a) { a["spokes"]["fewest"] = 5; });
    refuses([](auto& a) { a["cuts"] = {{1, 2, 3}}; });
    refuses([](auto& a) { a["fromEdge"] = -1; });
}

TEST(BoardCopper, TheBoardOfTheBenchmark) {
    bench::CopperBoard board;
    Filler filler;
    EXPECT_TRUE(filler.follow(board.design));
    EXPECT_TRUE(filler.fill(board.design.fillings));
    EXPECT_EQ(bench::CopperBoard::wrong(board.design), QString());
    // And after one via has moved it is as filled from nothing.
    board.moveVia();
    EXPECT_TRUE(filler.follow(board.design));
    EXPECT_TRUE(filler.fill(board.design.fillings));
    EXPECT_EQ(bench::CopperBoard::wrong(board.design), QString());
    EXPECT_TRUE(board.isJoined());
    Design fresh = board.design;
    fresh.fillings.clear();
    fillAll(fresh);
    for (const CopperArea& area : fresh.layout.areas) {
        EXPECT_EQ(copperOn(board.design, area.id), copperOn(fresh, area.id));
    }
}

} // namespace
} // namespace bl::board
