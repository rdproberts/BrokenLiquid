// The layout of a board: places, copper, what is joined, and how little an edit costs.

#include "bench/LayoutFixture.h"
#include "board/BoardDocument.h"
#include "board/Continuity.h"
#include "board/DesignFile.h"
#include "board/LayoutUpdate.h"
#include "core/ProcessInfo.h"

#include <QSet>
#include <QTemporaryDir>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>
#include <random>

namespace bl::board {
namespace {

using bench::idOf;
using planar::Area;
using planar::kPerMm;
using planar::Ring;

constexpr Layer kTop{LayerKind::Copper}, kBottom{LayerKind::Copper, true};

Point mm(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }

// --- layers and places ---------------------------------------------------------------------------------

TEST(BoardLayout, LayersOfEveryBoard) {
    for (int count = 1; count <= kMostCopper; ++count) {
        const Stack stack = stackOf(count);
        EXPECT_EQ(stack.thickness(), 1'600'000) << count;
        const QList<Layer> copper = copperLayers(stack);
        ASSERT_EQ(copper.size(), count);
        for (int i = 0; i < count; ++i) {
            EXPECT_EQ(copperIndex(stack, copper[i]), i);
            EXPECT_EQ(layer(keyOf(copper[i])), copper[i]);
            EXPECT_EQ(copperIndex(stack, flipped(copper[i], count)), count == 1 ? -1 : count - 1 - i);
        }
        EXPECT_EQ(copperIndex(stack, {LayerKind::Copper, false, count}), -1);
        EXPECT_EQ(allLayers(stack).size(), count + 11);
    }
    EXPECT_EQ(stackOf(4).between[1].thickness, 1'075'000);
    Stack one = stackOf(1);
    EXPECT_EQ(copperLayers(one), QList<Layer>{kTop});
    one.onlyBottom = true;
    EXPECT_EQ(copperLayers(one), QList<Layer>{kBottom});
    EXPECT_EQ(copperIndex(one, kTop), -1);
}

TEST(BoardLayout, PlacesWorkedOutByHand) {
    const Point p = mm(1, 2), at = mm(10, 20);
    EXPECT_EQ((Place{at, 0, false}.apply(p)), mm(11, 22));
    EXPECT_EQ((Place{at, 90, false}.apply(p)), mm(8, 21));
    EXPECT_EQ((Place{at, 180, false}.apply(p)), mm(9, 18));
    EXPECT_EQ((Place{at, 270, false}.apply(p)), mm(12, 19));
    EXPECT_EQ((Place{at, 0, true}.apply(p)), mm(9, 22));   // seen from above, the other way round
    EXPECT_EQ((Place{at, 90, true}.apply(p)), mm(8, 19));  // then turned as on the top
    EXPECT_EQ((Place{at, 270, true}.apply(p)), mm(12, 21));

    Pad pad{.number = "1", .at = p, .size = mm(2, 1), .angle = 30};
    Pad on = Place{at, 90, false}.apply(pad);
    EXPECT_EQ(on.angle, 120.0);
    EXPECT_FALSE(on.bottom);
    on = Place{at, 90, true}.apply(pad);
    EXPECT_EQ(on.angle, 60.0);
    EXPECT_TRUE(on.bottom);
    pad.bottom = true;
    EXPECT_FALSE((Place{at, 10, true}.apply(pad).bottom));
}

// Copper, print and holes of a placed footprint against its own ones, moved corner by corner in floating point.
TEST(BoardLayout, PadsAndPrintAtEveryAngleOnBothSides) {
    const QList<Pad> pads{
        {.shape = PadShape::Circle, .at = mm(1, 2), .size = mm(1.5, 1.5)},
        {.shape = PadShape::Rectangle, .at = mm(-3, 0.5), .size = mm(2, 0.6), .angle = 25},
        {.shape = PadShape::Rounded, .at = mm(4, -2), .size = mm(1, 3), .angle = 90, .corner = 250'000},
        {.shape = PadShape::Obround, .at = mm(0, -4), .size = mm(1.6, 2.6), .angle = 10, .hole = Hole{800'000, 1'500'000}},
        {.shape = PadShape::Polygon, .at = mm(6, 1), .angle = 300, .outline = {mm(0, 0), mm(2, 0), mm(2, 0.5), mm(0.5, 0.5), mm(0, 2)}},
    };
    const Layer silk{LayerKind::Silkscreen};
    const QList<Print> prints{
        {silk, PrintLine{mm(-2, 1), mm(3, 2.5), 150'000}},
        {silk, PrintArc{mm(1, 1), 2'000'000, 120'000, 20, 75}},
        {{LayerKind::Notes, true}, PrintArea{{mm(0, 0), mm(3, 0), mm(0, 1)}}},
        {{LayerKind::Copper, false, 1}, PrintArc{mm(1, 1), 2'000'000, 120'000}},
        {silk, PrintText{mm(2, 3), "ABC", 1'000'000, 150'000, 35}},
    };
    const auto moved = [](const Area& area, const Place& place) {
        const double a = place.angle * std::numbers::pi / 180.0;
        std::vector<Ring> rings = area.rings();
        for (Ring& ring : rings) {
            for (Point& p : ring) {
                const double x = static_cast<double>(place.bottom ? -p.x : p.x), y = static_cast<double>(p.y);
                p = place.at + Point{std::llround(x * std::cos(a) - y * std::sin(a)), std::llround(x * std::sin(a) + y * std::cos(a))};
            }
        }
        return Area::clean(rings);
    };
    const auto same = [](const Area& a, const Area& b) { // a circle is cut into straight pieces elsewhere when it is turned
        return a.exclusiveOr(b).offset(-1'100).empty() && std::abs(a.area() - b.area()) < 2e-3 * a.area();
    };
    int looked = 0;
    for (const bool bottom : {false, true}) {
        for (int step = 0; step < 48; ++step) {
            const Place place{mm(12.3456, -7.6543), step * 7.5, bottom};
            for (const Pad& pad : pads) {
                const Pad on = place.apply(pad);
                ASSERT_TRUE(same(copperOf(on), moved(copperOf(pad), place))) << "pad " << static_cast<int>(pad.shape) << " at " << place.angle << bottom;
                ASSERT_TRUE(!pad.hole || same(holeOf(on), moved(holeOf(pad), place))) << place.angle << bottom;
                ASSERT_EQ(on.bottom, bottom);
                ++looked;
            }
            for (const Print& print : prints) {
                const Print on = place.apply(print, 4);
                ASSERT_TRUE(same(areaOf(on), moved(areaOf(print), place))) << "print " << print.shape.index() << " at " << place.angle << bottom;
                ASSERT_EQ(on.layer, bottom ? flipped(print.layer, 4) : print.layer);
            }
        }
    }
    EXPECT_EQ(looked, 2 * 48 * 5);
}

TEST(BoardLayout, ArcsGoOverTheirThirdPoint) {
    std::mt19937 rng(5);
    std::uniform_int_distribution<Length> place(-20 * kPerMm, 20 * kPerMm);
    int round = 0;
    for (int i = 0; i < 500; ++i) {
        const Track t{.width = 250'000, .from = {place(rng), place(rng)}, .to = {place(rng), place(rng)}, .over = Point{place(rng), place(rng)}};
        const std::vector<Point> way = along(t);
        ASSERT_EQ(way.front(), t.from);
        ASSERT_EQ(way.back(), t.to);
        double nearest = 1e18, turns = 0.0;
        const auto v = [&](std::size_t k) { return std::pair(double(way[k + 1].x - way[k].x), double(way[k + 1].y - way[k].y)); };
        for (std::size_t k = 0; k + 1 < way.size(); ++k) {
            const auto [x, y] = v(k);
            const double px = double(t.over->x - way[k].x), py = double(t.over->y - way[k].y);
            const double u = std::clamp((px * x + py * y) / (x * x + y * y), 0.0, 1.0);
            nearest = std::min(nearest, std::hypot(px - u * x, py - u * y));
            if (k > 0) {
                const auto [ax, ay] = v(k - 1);
                turns += std::atan2(ax * y - ay * x, ax * x + ay * y);
            }
        }
        if (way.size() == 2) { // as good as straight, or the long way round outside every board: over 1 m across
            const double bx = double(t.to.x - t.from.x), by = double(t.to.y - t.from.y), ax = double(t.over->x - t.from.x), ay = double(t.over->y - t.from.y);
            const double base = std::hypot(bx, by), one = std::hypot(ax, ay), other = std::hypot(ax - bx, ay - by);
            const double radius = base * one * other / (2.0 * std::abs(ax * by - ay * bx));
            ASSERT_TRUE(nearest < 510.0 || (radius > 1e9 && std::max(one, other) > base)) << i;
            continue;
        }
        ++round;
        ASSERT_LT(nearest, 510.0) << i;
        ASSERT_LT(std::abs(turns), 2 * std::numbers::pi) << i; // once round at most
        if (!isOnBoard(t)) {
            continue; // nobody can draw such a track, and areas end there
        }
        const Area copper = copperOf(t);
        for (std::size_t k = 0; k < way.size(); k += 1 + way.size() / 7) {
            ASSERT_TRUE(copper.contains(way[k])) << i;
        }
        const double length = [&] {
            double sum = 0.0;
            for (std::size_t k = 0; k + 1 < way.size(); ++k) {
                sum += std::hypot(v(k).first, v(k).second);
            }
            return sum;
        }();
        ASSERT_LE(copper.area(), (length + 3e5) * 250'000 * 1.01) << i;
    }
    EXPECT_GT(round, 480);
    // Straight, and as good as straight.
    EXPECT_EQ(along({.from = {0, 0}, .to = {10, 0}, .over = Point{5, 0}}).size(), 2u);
    EXPECT_EQ(along({.from = mm(0, 0), .to = mm(10, 0), .over = Point{5'000'000, 300}}).size(), 2u);
    EXPECT_GT(along({.from = mm(0, 0), .to = mm(10, 0), .over = Point{100'000, 300}}).size(), 2u); // 7 um beside the middle
    EXPECT_FALSE(isOnBoard({.from = mm(-700, 0), .to = mm(700, 0), .over = mm(0, 799.9999) + mm(0, 300)}));
}

// --- what is joined ------------------------------------------------------------------------------------

// The same answer the slow way: every two pieces, then every two places.
struct Slow {
    struct Shape {
        Piece piece;
        std::vector<int> layers;
        Area area;
        std::vector<Point> places;
    };
    int lines = 0;
    double length = 0.0;
    bool close = false; // two pieces that miss each other by less than arcs are drawn exactly
    std::vector<std::vector<Piece>> groups;

    Slow(const Design& d, const QUuid& net, const QHash<QUuid, Area>& filled) {
        std::vector<Shape> all;
        const int count = static_cast<int>(d.layout.stack.copper.size());
        std::vector<int> every(static_cast<std::size_t>(count));
        std::iota(every.begin(), every.end(), 0);
        const Parts parts(d);
        for (const Placement& p : d.layout.placements) {
            for (const PlacedPad& on : parts.pads(p)) {
                if (on.net == net) {
                    std::vector<int> layers = every;
                    if (!on.pad.hole) { // none on the side of a board that has no copper there
                        const int side = copperIndex(d.layout.stack, {LayerKind::Copper, on.pad.bottom});
                        layers = side < 0 ? std::vector<int>() : std::vector<int>{side};
                    }
                    all.push_back({{Piece::Kind::Pad, p.id, on.index}, layers, copperOf(on.pad), {on.pad.at}});
                }
            }
        }
        for (const Track& t : d.layout.tracks) {
            if (t.net == net) {
                all.push_back({{Piece::Kind::Track, t.id}, {copperIndex(d.layout.stack, t.layer)}, copperOf(t), {t.from, t.to}});
            }
        }
        for (const Via& v : d.layout.vias) {
            if (v.net == net) {
                all.push_back({{Piece::Kind::Via, v.id}, every, copperOf(v), {v.at}});
            }
        }
        for (const CopperArea& a : d.layout.areas) {
            if (a.net == net && filled.contains(a.id)) { // the test's areas have no holes
                int index = 0;
                for (const Ring& ring : filled.constFind(a.id)->rings()) {
                    std::vector<Point> corners; // lines go to those at least 1 mm from the last one
                    for (Point p : ring) {
                        if (corners.empty() || std::abs(p.x - corners.back().x) >= kPerMm || std::abs(p.y - corners.back().y) >= kPerMm) {
                            corners.push_back(p);
                        }
                    }
                    all.push_back({{Piece::Kind::Area, a.id, index++}, {copperIndex(d.layout.stack, a.layer)}, Area(ring), corners});
                }
            }
        }
        std::vector<std::size_t> up(all.size());
        std::iota(up.begin(), up.end(), 0u);
        const auto root = [&](std::size_t i) {
            while (up[i] != i) i = up[i];
            return i;
        };
        for (std::size_t i = 0; i < all.size(); ++i) {
            for (std::size_t k = 0; k < i; ++k) {
                if (std::ranges::any_of(all[i].layers, [&](int l) { return std::ranges::find(all[k].layers, l) != all[k].layers.end(); })) {
                    const double gap = all[i].area.distance(all[k].area);
                    close = close || (gap > 0.0 && gap < 1'100.0);
                    if (gap <= 0.0) {
                        up[root(i)] = root(k);
                    }
                }
            }
        }
        std::map<std::size_t, std::vector<Piece>> together;
        std::map<std::size_t, bool> padded;
        for (std::size_t i = 0; i < all.size(); ++i) {
            together[root(i)].push_back(all[i].piece);
            padded[root(i)] |= all[i].piece.kind == Piece::Kind::Pad;
        }
        for (auto& [_, pieces] : together) {
            std::ranges::sort(pieces);
            groups.push_back(pieces);
        }
        struct Line {
            double length;
            std::size_t a, b;
        };
        std::vector<Line> possible, chosen;
        for (std::size_t i = 0; i < all.size(); ++i) {
            for (std::size_t k = 0; k < i; ++k) {
                if (root(i) != root(k)) {
                    double best = 1e18;
                    for (Point p : all[i].places) {
                        for (Point o : all[k].places) best = std::min(best, std::hypot(double(p.x - o.x), double(p.y - o.y)));
                    }
                    possible.push_back({best, root(i), root(k)});
                }
            }
        }
        std::ranges::sort(possible, {}, &Line::length);
        std::map<std::size_t, std::size_t> over;
        const auto top = [&](std::size_t i) {
            while (over.contains(i)) i = over[i];
            return i;
        };
        for (const Line& l : possible) {
            if (top(l.a) != top(l.b)) {
                over[top(l.a)] = top(l.b);
                chosen.push_back(l);
            }
        }
        for (bool again = true; again;) {
            std::map<std::size_t, int> ends;
            for (const Line& l : chosen) ++ends[l.a], ++ends[l.b];
            again = std::erase_if(chosen, [&](const Line& l) { return (ends[l.a] == 1 && !padded[l.a]) || (ends[l.b] == 1 && !padded[l.b]); }) > 0;
        }
        lines = static_cast<int>(chosen.size());
        for (const Line& l : chosen) length += l.length;
    }
};

struct Random {
    std::mt19937 rng;
    QRandomGenerator ids;
    explicit Random(unsigned seed) : rng(seed), ids(seed) {}
    int below(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }
    Point place() { return {below(801) * 50'000, below(801) * 50'000}; } // 40 mm square
};

// Few nets with much copper, so that much of it meets.
Design crowded(Random& random, QHash<QUuid, Area>& filled) {
    Design d;
    Footprint small = bench::twoPads(), holes;
    holes.name = "HOLES";
    holes.pads = {{.number = "1", .shape = PadShape::Circle, .at = mm(-2.5, 0), .size = mm(2, 2), .hole = Hole{1'000'000, 1'000'000}},
                  {.number = "2", .shape = PadShape::Obround, .at = mm(2.5, 0), .size = mm(1.6, 2.4), .angle = 15, .hole = Hole{900'000, 900'000}},
                  {.number = "", .shape = PadShape::Circle, .at = mm(0, 3), .size = mm(3, 3), .hole = Hole{3'000'000, 3'000'000, false}}};
    d.keep(small);
    d.keep(holes);
    d.layout.stack = stackOf(1 + random.below(4));
    const int nets = 2 + random.below(3), parts = 4 + random.below(10);
    for (int i = 0; i < nets; ++i) {
        d.circuit.nets.append({.id = idOf(random.ids), .name = QStringLiteral("NET%1").arg(i), .given = true});
    }
    for (int i = 0; i < parts; ++i) {
        const Component c{.id = idOf(random.ids), .reference = QStringLiteral("X%1").arg(i), .footprint = random.below(3) ? "0603" : "HOLES"};
        d.circuit.components.append(c);
        for (const char* pin : {"1", "2"}) {
            d.circuit.nets[random.below(nets)].pins.append({{}, c.id, pin});
        }
        d.layout.placements.put({.id = idOf(random.ids), .component = c.id, .place = {random.place(), 15.0 * random.below(24), random.below(2) == 1}});
    }
    const QList<Layer> layers = copperLayers(d.layout.stack);
    const auto net = [&] { return d.circuit.nets[random.below(nets)].id; };
    const auto layer = [&] { return layers[random.below(static_cast<int>(layers.size()))]; };
    for (int i = 10 + random.below(30); i-- > 0;) {
        Track t{.id = idOf(random.ids), .net = net(), .layer = layer(), .width = 100'000 * (1 + random.below(6)), .from = random.place(), .to = random.place()};
        if (random.below(4) == 0) {
            t.over = random.place();
            if (!isOnBoard(t)) { // the long way round, further out than there can be copper
                t.over.reset();
            }
        }
        d.layout.tracks.put(t);
    }
    for (int i = random.below(12); i-- > 0;) {
        d.layout.vias.put({.id = idOf(random.ids), .net = net(), .at = random.place()});
    }
    for (int i = random.below(3); i-- > 0;) {
        const Point a = random.place(), b = random.place();
        const CopperArea area{.id = idOf(random.ids), .net = net(), .layer = layer(), .outline = {a, b, {a.x, b.y}}};
        d.layout.areas.put(area);
        Ring ring(area.outline.begin(), area.outline.end());
        Area cut = Area(ring).subtract(Area::track(random.place(), random.place(), 1'000'000)); // in one or more pieces
        double sum = 0.0;
        for (const Ring& piece : cut.rings()) {
            sum += Area(piece).area();
        }
        filled[area.id] = sum > 1.001 * cut.area() ? Area(ring) : cut; // no holes, the slow search does not know them
    }
    return d;
}

std::string namesOf(const std::vector<Piece>& pieces) {
    std::string all;
    for (const Piece& p : pieces) {
        all += "PTVA"[static_cast<int>(p.kind)] + p.id.toString().mid(1, 8).toStdString() + "/" + std::to_string(p.index) + " ";
    }
    return all;
}

TEST(BoardLayout, OpenConnectionsAsByASlowSearch) {
    int lines = 0, joined = 0, left = 0, areas = 0;
    for (unsigned seed = 1; seed <= 200; ++seed) {
        Random random(seed);
        QHash<QUuid, Area> filled;
        const Design d = crowded(random, filled);
        Continuity found;
        found.follow(d);
        for (auto it = filled.cbegin(); it != filled.cend(); ++it) {
            found.setCopper(it.key(), it.value());
        }
        for (const Net& net : d.circuit.nets) {
            const Slow slow(d, net.id, filled);
            if (slow.close) {
                ++left;
                continue;
            }
            double length = 0.0;
            for (const OpenLine& l : found.open(net.id)) {
                length += std::hypot(double(l.to.x - l.from.x), double(l.to.y - l.from.y));
            }
            ASSERT_EQ(static_cast<int>(found.open(net.id).size()), slow.lines) << "board " << seed << " " << net.name.toStdString();
            ASSERT_NEAR(length, slow.length, 1.0 + 1e-9 * slow.length) << "board " << seed << " " << net.name.toStdString();
            for (const auto& group : slow.groups) {
                ASSERT_EQ(namesOf(found.joined(group.front())), namesOf(group)) << "board " << seed;
                joined += group.size() > 1;
                areas += group.back().kind == Piece::Kind::Area;
            }
            lines += slow.lines;
        }
    }
    EXPECT_GT(lines, 500);
    EXPECT_GT(joined, 500);
    EXPECT_GT(areas, 50);
    EXPECT_LT(left, 40);
}

TEST(BoardLayout, WhatJoinsAndWhatDoesNot) {
    Design d;
    d.keep(bench::twoPads());
    const QUuid net = QUuid::createUuid();
    QRandomGenerator ids(1);
    std::vector<QUuid> placed;
    Net all{.id = net, .name = "N", .given = true};
    for (int i = 0; i < 2; ++i) {
        const Component c{.id = idOf(ids), .reference = QStringLiteral("R%1").arg(i + 1), .footprint = "0603"};
        d.circuit.components.append(c);
        all.pins.append({{}, c.id, "1"});
        placed.push_back(idOf(ids));
        d.layout.placements.put({.id = placed.back(), .component = c.id, .place = {mm(10 * i, 0), 0, i == 1}});
    }
    d.circuit.nets = {all};
    Continuity c;
    EXPECT_EQ(c.follow(d), std::vector<QUuid>{net});
    ASSERT_EQ(c.open().size(), 1u);
    const QUuid firstNet = c.open()[0].net;
    EXPECT_EQ(firstNet, net);
    const Point a = mm(-0.8, 0), b = mm(10.8, 0); // pin 1 of each; the second is on the bottom
    EXPECT_EQ(c.open()[0].from == a ? c.open()[0].to : c.open()[0].from, b);

    const Track top{.id = idOf(ids), .net = net, .layer = kTop, .from = a, .to = b}; // over the other pad, a layer too high
    d.layout.tracks.put(top);
    c.follow(d);
    ASSERT_EQ(c.open(net).size(), 1u);
    EXPECT_EQ(c.open(net)[0].from, c.open(net)[0].to); // only a via is missing
    const Via via{.id = idOf(ids), .net = net, .at = b};
    d.layout.vias.put(via);
    EXPECT_EQ(c.follow(d), std::vector<QUuid>{net});
    EXPECT_TRUE(c.open().empty());
    EXPECT_EQ(c.joined({Piece::Kind::Via, via.id}).size(), 4u);

    // One nanometre is a gap.
    const auto shortened = [&](Length gap) {
        d.layout.tracks.edit(top.id, [&](Track& t) { t.from = {-400'000 + 100'000 + gap, 0}; }); // the pad's right edge, half the width
        c.follow(d);
        return c.open().size();
    };
    EXPECT_EQ(shortened(0), 0u);
    EXPECT_EQ(shortened(1), 1u);

    EXPECT_TRUE(c.follow(d).empty());
    d.layout.tracks.edit(top.id, [&](Track& t) { t.net = {}; }); // of no net: joins nothing
    EXPECT_EQ(c.follow(d), std::vector<QUuid>{net});
    EXPECT_TRUE(c.joined({Piece::Kind::Track, top.id}).empty());
    EXPECT_EQ(c.open().size(), 1u);
    d.circuit.nets[0].pins.removeLast(); // one pad needs no line, whatever else lies about
    EXPECT_EQ(c.follow(d), std::vector<QUuid>{net});
    EXPECT_TRUE(c.open().empty());
}

// --- edits ---------------------------------------------------------------------------------------------

std::vector<OpenLine> afresh(const Design& d) {
    Continuity c;
    c.follow(d);
    return c.open();
}

TEST(BoardLayout, EditsAndUndoAsWorkedOutFromNothing) {
    Design start = bench::boardOf(70);
    bench::route(start, 700);
    BoardDocument d("Board", start);
    ASSERT_TRUE(d.continuity().open().empty());
    Random random(9);
    std::vector<Layout> steps{d.design().layout};
    const auto check = [&](const char* what, int i) {
        ASSERT_EQ(d.continuity().open(), afresh(d.design())) << what << " " << i;
    };
    const auto any = [&](const auto& items) { return (*std::next(items.begin(), random.below(static_cast<int>(items.size())))).id; };
    std::size_t most = 0;
    for (int i = 0; i < 120; ++i) {
        const auto edit = [&](Design& design) {
            Layout& l = design.layout;
            switch (random.below(8)) {
            case 0: l.tracks.remove(any(l.tracks)); break;
            case 1: l.tracks.edit(any(l.tracks), [&](Track& t) { t.to = t.to + Point{500'000, 0}; }); break;
            case 2: l.vias.remove(any(l.vias)); break;
            case 3: l.placements.edit(any(l.placements), [&](Placement& p) { p.place.at = p.place.at + mm(3, 1); p.place.angle = 45; }); break;
            case 4: l.placements.edit(any(l.placements), [&](Placement& p) { p.place.bottom = !p.place.bottom; }); break;
            case 5: l.tracks.put({.id = idOf(random.ids), .net = design.circuit.nets[random.below(static_cast<int>(design.circuit.nets.size()))].id,
                                  .from = random.place(), .to = random.place()}); break;
            case 6: design.circuit.pages[0].lines.removeAt(random.below(static_cast<int>(design.circuit.pages[0].lines.size()))); break;
            default: if (i % 40 == 39) l.stack = stackOf(l.stack.copper.size() == 2 ? 4 : 2); else l.placements.remove(any(l.placements)); break;
            }
            return true;
        };
        if (i % 7 == 0) { // dragging first
            d.preview([&](Design& design) { edit(design); });
            check("drag", i);
            d.cancelPreview();
        }
        ASSERT_TRUE(d.transact("Edit", edit)) << i;
        check("edit", i);
        steps.push_back(d.design().layout);
        most = std::max(most, d.continuity().open().size());
    }
    EXPECT_GT(most, 20u);
    for (int i = 120; i-- > 0;) {
        d.undo();
        ASSERT_TRUE(d.design().layout == steps[static_cast<std::size_t>(i)]) << i;
        if (i % 5 == 0) check("undo", i);
    }
    EXPECT_TRUE(d.continuity().open().empty());
    for (int i = 1; i <= 120; ++i) {
        d.redo();
        ASSERT_TRUE(d.design().layout == steps[static_cast<std::size_t>(i)]) << i;
        if (i % 5 == 0) check("redo", i);
    }
}

TEST(BoardLayout, ListenersHearExactlyWhatChanged) {
    Design start = bench::boardOf(14);
    bench::route(start, 200);
    BoardDocument d("Board", start);
    std::vector<LayoutChange> heard;
    QObject::connect(&d, &BoardDocument::layoutChanged, [&](const LayoutChange& c) { heard.push_back(c); });
    const auto last = [&] {
        const LayoutChange c = heard.empty() ? LayoutChange{} : heard.back();
        heard.clear();
        return c;
    };
    const QUuid track = d.design().layout.tracks.begin()->id;
    d.transact("Width", [&](Design& x) { return x.layout.tracks.edit(track, [](Track& t) { t.width = 500'000; }); });
    LayoutChange c = last();
    EXPECT_EQ(c.tracks, std::vector<QUuid>{track});
    EXPECT_TRUE(c.placements.empty() && c.vias.empty() && !c.stack);
    d.undo();
    EXPECT_EQ(last().tracks, std::vector<QUuid>{track});
    d.preview([&](Design& x) { x.layout.tracks.remove(track); });
    EXPECT_EQ(last().tracks, std::vector<QUuid>{track});
    d.cancelPreview();
    EXPECT_EQ(last().tracks, std::vector<QUuid>{track});

    const auto of = [&](const QUuid& component) {
        const auto& all = d.design().layout.placements;
        return std::ranges::find(all, component, &Placement::component)->id;
    };
    const Component part = d.circuit().components[3];
    const auto update = [&] {
        d.transact("Update", [&](Design& x) { x.layout = LayoutUpdate(x).apply({}).design.layout; return true; });
    };
    d.transact("Value", [&](Design& x) { x.circuit.components[3].value = "1k"; return true; });
    EXPECT_TRUE(heard.empty()); // the layout waits until it is asked to follow
    update();
    EXPECT_EQ(last().placements, std::vector<QUuid>{of(part.id)});
    d.transact("Field", [&](Design& x) { x.circuit.components[3].partNumber = "123"; return true; });
    EXPECT_TRUE(heard.empty()); // nothing on the board says so
    d.transact("Page", [&](Design& x) { x.circuit.pages[0].name = "Other"; return true; });
    EXPECT_TRUE(heard.empty());

    Footprint wider = bench::twoPads();
    wider.pads[0].size.x += 100'000;
    d.transact("Footprint", [&](Design& x) { x.keep(wider); return true; });
    EXPECT_TRUE(heard.empty());
    update();
    EXPECT_EQ(last().placements.size(), static_cast<std::size_t>(std::ranges::count(d.circuit().components, QString("0603"), &Component::footprint)));
    d.transact("Same", [&](Design& x) { x.keep(wider); x.units.decimals = 5; return true; });
    EXPECT_TRUE(heard.empty());

    // A wire less: the parts at its ends have pads on other nets, or on none.
    QSet<QUuid> expected;
    const Design before = d.design();
    d.transact("Wire", [&](Design& x) { x.circuit.pages[0].lines.removeFirst(); return true; });
    EXPECT_TRUE(heard.empty());
    update();
    const Parts was(before), is(d.design());
    for (const Placement& p : d.design().layout.placements) {
        const auto a = was.pads(*before.layout.placements.find(p.id)), b = is.pads(p);
        if (!std::ranges::equal(a, b, {}, &PlacedPad::net, &PlacedPad::net)) {
            expected.insert(p.id);
        }
    }
    c = last();
    EXPECT_FALSE(expected.isEmpty());
    EXPECT_EQ(QSet<QUuid>(c.placements.begin(), c.placements.end()), expected);
}

TEST(BoardLayout, TheCircuitTakesTheLayoutAlongWhenAsked) {
    Design start = bench::boardOf(14);
    bench::route(start, 200);
    BoardDocument d("Board", start);
    const QUuid gone = d.circuit().components[2].id;
    const auto placed = [&](const QUuid& part) { return std::ranges::count(d.design().layout.placements, part, &Placement::component); };
    ASSERT_EQ(placed(gone), 1);
    EXPECT_TRUE(Parts(d.design()).waiting().empty());
    d.transact("Delete", [&](Design& x) {
        x.circuit.components.removeIf([&](const Component& c) { return c.id == gone; });
        x.circuit.pages[0].symbols.removeIf([&](const auto& s) { return s.part == gone; });
        return true;
    });
    EXPECT_EQ(placed(gone), 1); // it stays where it is
    const auto update = [&] {
        d.transact("Update", [&](Design& x) { x.layout = LayoutUpdate(x).apply({}).design.layout; return true; });
    };
    update();
    EXPECT_EQ(placed(gone), 0);
    d.undo();
    EXPECT_EQ(placed(gone), 1);
    d.undo();
    const QUuid fresh = QUuid::createUuid();
    d.transact("Add", [&](Design& x) {
        x.circuit.components.append({.id = fresh, .reference = "R99", .symbol = "two", .footprint = "0603"});
        x.circuit.pages[0].symbols.append({QUuid::createUuid(), fresh, 1, {bench::on(90, 90)}});
        return true;
    });
    const Parts parts(d.design());
    ASSERT_EQ(parts.waiting().size(), 1u);
    EXPECT_EQ(parts.waiting()[0].component->id, fresh);

    // Two nets become one: the copper of the net that is gone belongs to the other.
    const Circuit& circuit = d.circuit();
    const auto& page = circuit.pages[0];
    const auto pinOf = [&](int component) { return PinRef{{}, circuit.components[component].id, "1"}; };
    const auto netOf = [&](const PinRef& pin) { return Parts(d.design()).net(pin); };
    const PinRef one = pinOf(1), other = pinOf(3);
    const QUuid a = netOf(one), b = netOf(other);
    ASSERT_TRUE(!a.isNull() && !b.isNull() && a != b);
    const auto tracksOf = [&](const QUuid& net) { return std::ranges::count(d.design().layout.tracks, net, &Track::net); };
    ASSERT_GT(std::min(tracksOf(a), tracksOf(b)), 0);
    const Design before = d.design(); // the wire goes over pins of other parts, whose nets join as well
    const auto at = [&](int component) {
        const auto s = std::ranges::find(page.symbols, circuit.components[component].id, &electrical::PlacedSymbol::part);
        return s->pose.apply(bench::on(-1, 0));
    };
    const Point from = at(1), to = at(3);
    d.transact("Wire", [&](Design& x) { x.circuit.pages[0].lines.append({QUuid::createUuid(), from, to}); return true; });
    EXPECT_TRUE(d.design().layout.tracks == before.layout.tracks); // and so does the copper
    const QUuid now = netOf(one);
    update();
    EXPECT_EQ(now, netOf(other));
    EXPECT_TRUE(now == a || now == b);
    qsizetype sum = 0, joined = 0;
    for (const Net& net : before.circuit.nets) {
        if (net.id == now || std::ranges::find(d.circuit().nets, net.id, &Net::id) == d.circuit().nets.end()) {
            sum += std::ranges::count(before.layout.tracks, net.id, &Track::net);
            ++joined;
        }
    }
    EXPECT_GE(joined, 2);
    EXPECT_EQ(tracksOf(now), sum);
    EXPECT_EQ(tracksOf(now == a ? b : a), 0);
    EXPECT_EQ(d.design().layout.tracks.size(), before.layout.tracks.size());
}

TEST(BoardLayout, PartsInBlocksAreThereForEachUse) {
    Circuit c;
    QRandomGenerator ids(4);
    const Block block{idOf(ids), "Half"}, inside{idOf(ids), "Inside"}, orphan{idOf(ids), "Unused"};
    c.blocks = {block, inside, orphan};
    for (const char* name : {"R1", "R2", "R3", "R4", "R5"}) {
        c.components.append({.id = idOf(ids), .reference = name});
    }
    const auto symbol = [&](int part, int unit = 1) { return electrical::PlacedSymbol{idOf(ids), c.components[part].id, unit, {}}; };
    const auto use = [&](const Block& b, const char* name) { return electrical::BlockUse{.id = idOf(ids), .block = b.id, .name = name}; };
    c.pages = {{.id = idOf(ids), .symbols = {symbol(0), symbol(0, 2)}, .uses = {use(block, "Left"), use(block, "Right")}},
               {.id = idOf(ids), .block = block.id, .symbols = {symbol(1)}, .uses = {use(inside, "In"), use(block, "Again")}},
               {.id = idOf(ids), .block = inside.id, .symbols = {symbol(2)}},
               {.id = idOf(ids), .block = orphan.id, .symbols = {symbol(3)}}}; // R4 is in a block nobody uses, R5 on no page
    QStringList names;
    for (const PartUse& part : usesOf(c)) {
        names << referenceOf(c, *part.component, part.path);
    }
    EXPECT_EQ(names, (QStringList{"R1", "Left/R2", "Right/R2", "Left/In/R3", "Right/In/R3", "R5"}));
}

// --- files and cost ------------------------------------------------------------------------------------

TEST(BoardLayout, FilesHoldAllOfIt) {
    Design d = bench::boardOf(14);
    bench::route(d, 200);
    QRandomGenerator ids(8);
    const QUuid net = d.circuit.nets[0].id;
    Layout& l = d.layout;
    l.stack = stackOf(4);
    l.stack.between[0].material = "Something else";
    l.stack.bottomMask = 0;
    l.tracks.put({.id = idOf(ids), .net = net, .layer = {LayerKind::Copper, false, 2}, .width = 123'457, .from = {1, -2}, .to = mm(5, 5), .over = mm(5, 0), .locked = true});
    l.vias.put({.id = idOf(ids), .at = {3, 7}, .size = 450'001, .hole = 200'000, .locked = true});
    l.areas.put({.id = idOf(ids), .net = net, .layer = kBottom, .outline = {mm(0, 0), mm(9, 0), mm(9, 9)}, .distance = 250'000, .narrowest = 150'000,
                 .spokes = 3, .spokeWidth = 400'000, .spokeGap = 350'000, .spokeAngle = 45, .smallestIsland = 2'000'000, .order = -2, .locked = true});
    l.areas.put({.id = idOf(ids), .layer = kTop, .outline = {mm(0, 0), mm(9, 0), mm(9, 9)}, .pads = PadJoin::None});
    l.drawings.put({idOf(ids), {{LayerKind::Silkscreen, true}, PrintText{mm(600, -700), "Rev A", 1'000'000, 150'000, 90}}, true});
    l.drawings.put({idOf(ids), {{LayerKind::Notes}, PrintArc{mm(1, 1), 2'000'000, 100'000, 10, 20}}});
    l.keepOuts.put({.id = idOf(ids), .name = "Under the display", .outline = {mm(0, 0), mm(9, 0), mm(9, 9)}, .layers = {kTop}, .tracks = false, .vias = false,
                    .areas = false, .height = 2'500'000, .locked = true});
    l.placements.edit(l.placements.begin()->id, [](Placement& p) { p.locked = true; p.place.angle = 12.345; });
    followForm(d); // the keep-out gets its sketch, as it does in a document and in the file
    QTemporaryDir dir;
    for (const bool text : {false, true}) {
        const QString path = dir.filePath("x.blpcb");
        QString error;
        ASSERT_TRUE(saveDesign(d, path, &error, {}, text)) << error.toStdString();
        const LoadedDesign back = loadDesign(path);
        ASSERT_TRUE(back.ok) << back.error.toStdString();
        EXPECT_TRUE(back.design.layout == l) << text;
        EXPECT_TRUE(sameInput(back.design, d));
    }
}

TEST(BoardLayout, MistakesInFilesAreToldInWords) {
    Design d = bench::boardOf(7);
    bench::route(d, 100);
    const nlohmann::json good = toJson(d.layout);
    EXPECT_TRUE(layoutFrom(good) == d.layout);
    const auto refusal = [&](const std::function<void(nlohmann::json&)>& spoil) {
        nlohmann::json j = good;
        spoil(j);
        try {
            layoutFrom(j);
        } catch (const std::runtime_error& e) {
            return std::string(e.what());
        }
        return std::string("none");
    };
    const auto has = [](const std::string& text, const char* words) { return text.find(words) != std::string::npos; };
    EXPECT_TRUE(has(refusal([](auto& j) { j["schema"] = 2; }), "newer"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["stack"]["copper"].push_back(0.035); }), "go together"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["tracks"][0]["width"] = 0; }), "too small"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["tracks"][0]["layer"] = "top-mask"; }), "copper"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["tracks"][0]["layer"] = "middle"; }), "no layer"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["tracks"][1]["id"] = j["tracks"][0]["id"]; }), "same id"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["tracks"][0]["from"] = {900, 0}; }), "too large"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["placements"][1]["part"] = j["placements"][0]["part"]; }), "two places"));
    EXPECT_TRUE(has(refusal([](auto& j) { j["vias"][0].erase("hole"); }), "missing"));
}

// The memory of a hundred steps on a board with 50,000 tracks. With lists of its own each step would be 6 MB.
TEST(BoardLayout, UndoStepsOfALargeBoardAreSmall) {
    Design start = bench::boardOf(2000);
    bench::route(start, 50'000);
    ASSERT_GT(start.layout.tracks.size(), 40'000);
    ASSERT_LT(start.layout.tracks.size(), 60'000);
    BoardDocument d("Board", std::move(start));
    std::vector<QUuid> tracks;
    for (const Track& t : d.design().layout.tracks) {
        tracks.push_back(t.id);
    }
    const auto edit = [&](int i) {
        ASSERT_TRUE(d.transact("Width", [&](Design& x) {
            return x.layout.tracks.edit(tracks[static_cast<std::size_t>(i) * 397 % tracks.size()], [&](Track& t) { t.width = 300'000 + i; });
        }));
    };
    for (int i = 0; i < 6; ++i) {
        edit(i); // the first steps fill what is kept once
    }
    const double before = process::memoryUse().privateMB;
    for (int i = 6; i < 106; ++i) {
        edit(i);
    }
    const double grown = process::memoryUse().privateMB - before;
    RecordProperty("grownMB", std::to_string(grown));
    EXPECT_LT(grown, 10.0);
}

} // namespace
} // namespace bl::board
