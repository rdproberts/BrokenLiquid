// Copper, solder mask and print on the faces of a board: what covers what, at places worked out by hand, and that following a
// design gives the same as starting with it.

#include "BoardHand.h"
#include "board/Filling.h"
#include "board/SolidPrint.h"
#include "doc/PartModel.h"

#include <QRandomGenerator>

#include <cmath>

namespace bl::board {
namespace {

using namespace byhand;
using doc::PrintLayer;
using Kind = doc::PrintLayer::Kind;

bool covers(const planar::Triangles& t, double x, double y) {
    for (std::size_t i = 0; i + 2 < t.triangles.size(); i += 3) {
        int left = 0, right = 0;
        const auto &p = t.corners[t.triangles[i]], &q = t.corners[t.triangles[i + 1]], &r = t.corners[t.triangles[i + 2]];
        if (std::abs((double(q[0]) - p[0]) * (double(r[1]) - p[1]) - (double(q[1]) - p[1]) * (double(r[0]) - p[0])) < 1e-12) {
            continue; // no surface, and "on the line" everywhere along it
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const auto &a = t.corners[t.triangles[i + k]], &b = t.corners[t.triangles[i + (k + 1) % 3]];
            const double side = (double(b[0]) - a[0]) * (y - a[1]) - (double(b[1]) - a[1]) * (x - a[0]);
            left += side > 0.0, right += side < 0.0;
        }
        if (left == 0 || right == 0) {
            return true;
        }
    }
    return false;
}
// The colour one sees there from above, or from below; none: the board itself.
QColor seen(const std::vector<PrintLayer>& layers, double x, double y, bool bottom = false) {
    const PrintLayer* found = nullptr;
    for (const PrintLayer& l : layers) {
        if (l.bottom == bottom && (!found || std::abs(l.z) > std::abs(found->z)) && covers(l.shape, x, y)) {
            found = &l;
        }
    }
    return found ? found->color : QColor();
}
void addTrack(Design& d, Point from, Point to, bool bottom = false, Length width = mm) {
    d.layout.tracks.put({.id = QUuid::createUuid(), .layer = {LayerKind::Copper, bottom}, .width = width, .from = from, .to = to});
}

} // namespace

struct BoardPrint : testing::Test {
    static void SetUpTestSuite() { bench::needFonts(); }
};

TEST_F(BoardPrint, WhatLiesOnWhat) {
    Hand hand(40, 30);
    // Pads of 2 x 2 with the usual opening; the second with a hole of 1 mm.
    const Footprint f = drilled("Two", {{.at = at(0, 0), .size = at(2, 2)}, {.at = at(10, 0), .size = at(2, 2), .hole = Hole{mm, mm, true}}});
    hand.add("J1", f, {at(10, 10), 0});
    Design& d = hand.d;
    addTrack(d, at(10, 10), at(10, 20));                  // from the first pad upwards
    addTrack(d, at(20, 10), at(30, 10), true);            // from the second to the right, below
    d.layout.vias.put({.id = QUuid::createUuid(), .at = at(10, 20), .size = 2 * mm, .hole = mm});
    d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Silkscreen}, PrintLine{at(5, 10), at(15, 10), mm}}}); // across the first pad
    d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Silkscreen}, PrintLine{at(5, 25), at(60, 25), mm}}}); // and over the edge
    settle(d);
    SolidPrint print;
    const auto layers = print.layersOf(d);
    const Stack& stack = d.layout.stack;

    EXPECT_EQ(seen(layers, 10, 10.5), kFinishedCopper);
    EXPECT_EQ(seen(layers, 20.7, 10.7), kFinishedCopper);
    EXPECT_FALSE(seen(layers, 20, 10).isValid()) << "a hole";
    EXPECT_FALSE(seen(layers, 20.2, 10.2, true).isValid()) << "a hole, below";
    const QColor under = seen(layers, 10, 15);
    EXPECT_TRUE(under.isValid());
    EXPECT_NE(under, kFinishedCopper) << "the mask is over it";
    EXPECT_NE(under, stack.maskColor);
    EXPECT_FALSE(seen(layers, 10, 15, true).isValid()) << "the board is not of glass";
    EXPECT_EQ(seen(layers, 25, 10, true), under);
    EXPECT_FALSE(seen(layers, 25, 10).isValid());
    const QColor dent = seen(layers, 10, 20);
    EXPECT_LT(dent.lightness(), stack.maskColor.lightness());
    EXPECT_EQ(seen(layers, 10, 20, true), dent);
    EXPECT_EQ(seen(layers, 10.8, 20, true), under) << "the via on the other side";
    // The print stays off the pad and its opening, and ends with the board.
    EXPECT_EQ(seen(layers, 6, 10), stack.printColor);
    EXPECT_EQ(seen(layers, 10, 10), kFinishedCopper);
    EXPECT_EQ(seen(layers, 39.9, 25), stack.printColor);
    EXPECT_FALSE(seen(layers, 40.1, 25).isValid());
    for (const PrintLayer& l : layers) {
        EXPECT_TRUE(l.bottom ? l.z < 0.0 && l.z > -0.05 : l.z > 1.6 && l.z < 1.65);
    }
}

TEST_F(BoardPrint, WithoutAMaskTheCopperIsBare) {
    Hand hand(40, 30);
    addTrack(hand.d, at(10, 10), at(20, 10), true);
    hand.d.layout.stack.bottomMask = 0;
    settle(hand.d);
    EXPECT_EQ(seen(SolidPrint().layersOf(hand.d), 15, 10, true), kFinishedCopper);
}

TEST_F(BoardPrint, AnOpeningSomebodyHasDrawnShowsTheCopperUnderIt) {
    Hand hand(40, 30);
    addTrack(hand.d, at(5, 10), at(35, 10), false, 4 * mm);
    hand.d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Mask}, PrintArea{{at(10, 5), at(20, 5), at(20, 15), at(10, 15)}}}});
    settle(hand.d);
    const auto layers = SolidPrint().layersOf(hand.d);
    EXPECT_EQ(seen(layers, 15, 11), kFinishedCopper);
    EXPECT_EQ(seen(layers, 15, 14), kLaminate);
    EXPECT_NE(seen(layers, 25, 11), kFinishedCopper);
}

TEST_F(BoardPrint, ACopperAreaComesBackWithUndo) {
    Hand hand(40, 30);
    const CopperArea area{.id = QUuid::createUuid(), .layer = {LayerKind::Copper}, .outline = {at(10, 10), at(30, 10), at(30, 20), at(10, 20)}};
    hand.d.layout.areas.put(area);
    settle(hand.d);
    fillAll(hand.d);
    Design without = hand.d;
    without.layout.areas.remove(area.id);
    settle(without);
    SolidPrint print;
    const QColor copper = seen(print.layersOf(hand.d), 20, 15);
    ASSERT_TRUE(copper.isValid());
    EXPECT_FALSE(seen(print.layersOf(without), 20, 15).isValid());
    EXPECT_EQ(seen(print.layersOf(hand.d), 20, 15), copper);
}

TEST_F(BoardPrint, NothingWithoutABoard) {
    Design d;
    addTrack(d, at(0, 0), at(5, 5));
    settle(d);
    EXPECT_TRUE(SolidPrint().layersOf(d).empty());
    EXPECT_EQ(solidOf(d)->prints.size(), 1u);
}

// Following random edits against starting anew, which knows nothing of before.
TEST_F(BoardPrint, FollowingIsTheSameAsStartingAnew) {
    Design d = bench::solidBoard(40, 400);
    SolidPrint print;
    print.layersOf(d);
    QRandomGenerator random(7);
    for (int step = 0; step < 25; ++step) {
        const auto any = [&](const auto& list) { return list.sorted()[random.bounded(static_cast<int>(list.sorted().size()))]->id; };
        const Point by{random.bounded(-3, 4) * mm, random.bounded(-3, 4) * mm};
        switch (step % 5) {
        case 0: d.layout.placements.edit(any(d.layout.placements), [&](Placement& p) { p.place.at = p.place.at + by; }); break;
        case 1: d.layout.tracks.edit(any(d.layout.tracks), [&](Track& t) { t.to = t.to + by; }); break;
        case 2: d.layout.placements.edit(any(d.layout.placements), [](Placement& p) { p.place.bottom = !p.place.bottom; }); break;
        case 3: d.layout.vias.edit(any(d.layout.vias), [&](Via& v) { v.at = v.at + by; }); break;
        case 4: d.layout.tracks.edit(any(d.layout.tracks), [](Track& t) { t.layer.bottom = !t.layer.bottom; }); break;
        }
        settle(d);
        const auto now = print.layersOf(d);
        EXPECT_LT(print.made(), 200u) << "in step " << step;
        SolidPrint anew;
        const auto all = anew.layersOf(d);
        ASSERT_EQ(now.size(), all.size());
        for (std::size_t i = 0; i < all.size(); ++i) {
            EXPECT_EQ(now[i].color, all[i].color);
            EXPECT_EQ(now[i].shape.triangles.size(), all[i].shape.triangles.size()) << i << " in step " << step;
            auto a = now[i].shape.corners, b = all[i].shape.corners; // in another order
            std::ranges::sort(a), std::ranges::sort(b);
            EXPECT_EQ(a, b) << i << " in step " << step;
        }
    }
}

TEST_F(BoardPrint, ACopperChangeKeepsTheBodies) {
    Design d = bench::solidBoard(20, 100);
    SolidBoard solid;
    solid.follow(d);
    const Design first = d;
    const auto before = solid.part();
    EXPECT_FALSE(solid.follow(d));
    d.layout.tracks.edit(d.layout.tracks.sorted().front()->id, [](Track& t) { t.width *= 2; });
    settle(d);
    ASSERT_TRUE(solid.follow(d));
    EXPECT_NE(solid.part()->prints.front().print, before->prints.front().print);
    for (std::size_t i = 0; i < before->bodies.size(); ++i) {
        EXPECT_TRUE(before->bodies[i].shape.IsSame(solid.part()->bodies[i].shape));
    }
    // Undo asks for the one of before, after the one of now.
    const auto now = solid.part()->prints.front().print->layers(), earlier = before->prints.front().print->layers();
    const auto cornersOf = [](const std::vector<PrintLayer>& layers) {
        std::vector<std::vector<std::array<float, 2>>> all;
        for (const PrintLayer& l : layers) {
            std::ranges::sort(all.emplace_back(l.shape.corners));
        }
        return all;
    };
    EXPECT_NE(cornersOf(now), cornersOf(earlier));
    EXPECT_EQ(cornersOf(earlier), cornersOf(SolidPrint().layersOf(first)));
}

} // namespace bl::board
