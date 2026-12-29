#include "bench/FillBoard.h"
#include "planar/Fill.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <random>

namespace bl::planar {
namespace {

constexpr auto mm = kPerMm;

TEST(PlanarFill, FourLayersAndOneChangedVia) {
    bench::FillBoard board;
    board.prepare();
    auto layers = board.calculate();
    ASSERT_TRUE(board.correct(layers, false));
    board.moveVia();
    auto moved = board.calculate();
    ASSERT_TRUE(board.correct(moved, true));
    for (const auto& f : board.fills) EXPECT_EQ(f.tilesChanged(), 1u);
    bench::FillBoard fresh;
    fresh.prepare();
    fresh.moveVia();
    EXPECT_EQ(moved, fresh.calculate(1));
}

TEST(PlanarFill, EverySpokeAngleAndAClippedPad) {
    const auto region = Area::rectangle({-2 * mm, -2 * mm}, {2 * mm, 2 * mm});
    Obstacle pad{Circle{{}, 500'000}, 300'000, Join::Spokes, 160'000, 4};
    for (int degrees = 0; degrees < 360; ++degrees) {
        SCOPED_TRACE(degrees);
        pad.degrees = degrees;
        pad.count = 1 + degrees % 6;
        auto copper = fill(region, {&pad, 1}, {80'000, Islands::Remove});
        for (int i = 0; i < pad.count; ++i) {
            const double a = degrees + i * 360.0 / pad.count;
            EXPECT_TRUE(copper.contains(turned({650'000, 70'000}, a)));
            EXPECT_TRUE(copper.contains(turned({650'000, -70'000}, a)));
            EXPECT_FALSE(copper.contains(turned({650'000, 95'000}, a)));
            EXPECT_FALSE(copper.contains(turned({650'000, 0}, a + 180.0 / pad.count)));
        }
    }
    // Neither an odd minimum nor a spoke set too thin may cut the pad off.
    pad.degrees = 0;
    pad.count = 4;
    for (const Length width : {1LL, 100'000LL, 160'001LL}) {
        pad.spokeWidth = width;
        const auto copper = fill(region, {&pad, 1}, {160'001, Islands::Remove});
        EXPECT_TRUE(copper.contains({650'000, 79'000}));
        EXPECT_FALSE(copper.contains({650'000, 82'000}));
    }
    pad.spokeWidth = 160'000;
    pad.shape = Circle{{-2 * mm, 0}, 500'000};
    const Obstacle obstacles[]{pad, {Circle{{-1'300'000, 0}, 80'000}, 50'000}};
    const auto copper = fill(region, obstacles, {80'000});
    EXPECT_FALSE(copper.contains({-1'300'000, 0}));
    EXPECT_TRUE(copper.contains({-2 * mm, 650'000}));
    EXPECT_TRUE(copper.subtract(region).empty());
    pad.spokeWidth = 0;
    EXPECT_THROW(fill(region, {&pad, 1}), std::invalid_argument);
}

TEST(PlanarFill, NeckWidthRoundedCornersAndLooseIslands) {
    const auto region = Area::rectangle({}, {10 * mm, 6 * mm});
    const auto neck = [&](Length gap) {
        const Obstacle cuts[]{{Area::rectangle({4 * mm, 0}, {6 * mm, 3 * mm - gap / 2}), 0},
                              {Area::rectangle({4 * mm, 3 * mm + gap / 2}, {6 * mm, 6 * mm}), 0}};
        return fill(region, cuts, {200'000});
    };
    const auto closed = neck(190'000);
    EXPECT_FALSE(closed.contains({5 * mm, 3 * mm}));
    EXPECT_FALSE(closed.contains({1, 1}));
    EXPECT_TRUE(closed.contains({100'000, 1}));
    EXPECT_TRUE(neck(210'000).contains({5 * mm, 3 * mm}));

    const Obstacle cuts[]{
        {Area::rectangle({mm, -mm}, {2 * mm, 7 * mm}), 0},
        {Area::rectangle({4 * mm, -mm}, {5 * mm, 7 * mm}), 0},
        {Circle{{mm / 2, mm}, 100'000}, 200'000, Join::Solid},
        {Circle{{3 * mm, 3 * mm}, 500'000}, 0}};
    auto connected = fill(region, cuts, {0, Islands::Remove});
    EXPECT_TRUE(connected.contains({mm / 2, mm}));
    EXPECT_FALSE(connected.contains({3 * mm, mm}));
    EXPECT_FALSE(connected.contains({8 * mm, mm}));
    auto large = fill(region, cuts, {0, Islands::BelowArea, 11.5 * mm * mm});
    EXPECT_TRUE(large.contains({mm / 2, mm})); // small, but joined
    EXPECT_FALSE(large.contains({3 * mm, mm})); // its hole takes it below the limit
    EXPECT_TRUE(large.contains({8 * mm, mm}));
}

TEST(PlanarFill, RandomParallelTracksLeaveOnlyWideEnoughPassages) {
    std::mt19937 gen(896);
    const auto region = Area::rectangle({-3 * mm, -3 * mm}, {3 * mm, 3 * mm});
    for (int k = 0; k < 200; ++k) {
        const Length width = 60'000 + static_cast<Length>(gen() % 300'000);
        const Length clearance = 50'000 + static_cast<Length>(gen() % 100'000);
        const Length halfTrack = 70'000 + static_cast<Length>(gen() % 180'000);
        const Length room = static_cast<Length>(gen() % (2 * width));
        const auto angle = static_cast<double>(gen() % 180);
        const auto track = [&](Length y) {
            return Obstacle{Line{turned({-2 * mm, y}, angle), turned({2 * mm, y}, angle), halfTrack}, clearance};
        };
        const auto y = halfTrack + clearance + room / 2;
        const Obstacle cuts[]{track(y), track(-y)};
        const auto copper = fill(region, cuts, {width});
        if (room < width) EXPECT_FALSE(copper.contains({}));
        // Allow the outward chord tolerance on both sides and two grid crossings.
        if (room > width + 1010) EXPECT_TRUE(copper.contains({}));
        for (const auto& cut : cuts) EXPECT_GE(distance(cut.shape, copper).nm, clearance);
    }
}

TEST(PlanarFill, ArcTrackAndSolidPadsRespectAnotherNetsClearance) {
    const auto region = Area::rectangle({-5 * mm, -5 * mm}, {5 * mm, 5 * mm});
    const Arc arc{{}, {3 * mm, 0}, {0, 3 * mm}, false, 120'000};
    const Obstacle cuts[]{{arc, 200'000}, {Circle{{3 * mm, 0}, 500'000}, 0, Join::Solid}};
    const auto copper = fill(region, cuts, {150'000});
    EXPECT_FALSE(copper.contains({3 * mm, 0}));
    EXPECT_TRUE(copper.contains({-3 * mm, 0}));
    EXPECT_GE(distance(copper, arc).nm, 200'000);
    EXPECT_EQ(copper, Area::clean(copper.rings()));
}

TEST(PlanarFill, AChangeAcrossTilesCanDetachADistantIsland) {
    auto board = Area::rectangle({}, {84 * mm, 37 * mm});
    Fill model(board, {100'000, Islands::Remove});
    model.put(0, {Circle{{mm, mm}, 80'000}, 100'000, Join::Solid});
    model.put(1, {Line{{32 * mm, 0}, {32 * mm, 36 * mm}, 300'000}, 120'000});
    EXPECT_TRUE(model.calculate().contains({80 * mm, mm}));
    model.put(2, {Circle{{32 * mm, 37 * mm}, 600'000}, 120'000});
    EXPECT_FALSE(model.calculate(3).contains({80 * mm, mm}));
    EXPECT_EQ(model.tilesChanged(), 2u);
    model.remove(2);
    EXPECT_TRUE(model.calculate().contains({80 * mm, mm}));
    EXPECT_EQ(model.tilesChanged(), 2u);
}

TEST(PlanarFill, RandomChangesMatchFreshRingsAndThreadCounts) {
    const auto board = Area::rectangle({-mm, -mm}, {40 * mm, 33 * mm}, 4 * mm)
                           .subtract(Area::rectangle({7 * mm, 7 * mm}, {16 * mm, 20 * mm}));
    const FillRules rules{125'000};
    Fill changes(board, rules);
    std::mt19937 gen(731);
    const auto point = [&] { return Point{static_cast<Length>(gen() % (40 * mm)), static_cast<Length>(gen() % (33 * mm))}; };
    std::vector<Obstacle> pads;
    for (int i = 0; i < 50; ++i) {
        pads.push_back({Circle{point(), 380'000}, 150'000});
        changes.put(i, pads.back());
    }
    for (int i = 0; i < 30; ++i) {
        SCOPED_TRACE(i);
        const auto id = gen() % pads.size();
        pads[id].shape = Line{point(), point(), 110'000};
        changes.put(static_cast<int>(id), pads[id]);
        const auto result = changes.calculate(3);
        EXPECT_EQ(result, fill(board, pads, rules));
        EXPECT_EQ(result, Area::clean(result.rings()));
        EXPECT_EQ(changes.calculate(), result);
        EXPECT_EQ(changes.tilesChanged(), 0u);
    }
}

// A separate test for every sample: a disk can rest here if it stays in
// the rectangle and outside every inflated pad. Any such disk must be full.
TEST(PlanarFill, RandomBoardsAgainstRollingDisks) {
    std::mt19937 gen(124);
    constexpr Length radius = 80'000;
    constexpr Length side = 6 * mm;
    const auto region = Area::rectangle({}, {side, side});
    const auto coord = [&] { return static_cast<Length>(gen() % side); };
    for (int trial = 0; trial < 25; ++trial) {
        std::vector<Obstacle> pads;
        for (int i = 0; i < 14; ++i) {
            pads.push_back({Circle{{coord(), coord()}, 100'000 + static_cast<Length>(gen() % 500'000)},
                            50'000 + static_cast<Length>(gen() % 180'000)});
        }
        const auto copper = fill(region, pads, {2 * radius});
        for (const auto& pad : pads) {
            EXPECT_GE(distance(pad.shape, copper).nm, static_cast<double>(pad.clearance));
        }
        const auto room = [&](Point p) {
            double gap = static_cast<double>(std::min({p.x, p.y, side - p.x, side - p.y}));
            for (const auto& pad : pads) {
                const auto& [c, r] = std::get<Circle>(pad.shape);
                gap = std::min(gap, std::hypot(p.x - c.x, p.y - c.y) - static_cast<double>(r + pad.clearance));
            }
            return gap;
        };
        for (int i = 0; i < 1000; ++i) {
            const Point p{coord(), coord()};
            const auto available = room(p);
            if (copper.contains(p)) {
                EXPECT_GE(available, 0);
            } else if (available > 0) {
                EXPECT_LE(available, radius + 1000);
                for (int angle = 0; angle < 360; angle += 20) {
                    EXPECT_LE(room(p + turned({radius - 1000, 0}, angle)), radius + 1000);
                }
            }
        }
    }
}

} // namespace
} // namespace bl::planar
