#include "planar/Neighbours.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace bl::planar {
namespace {

TEST(PlanarNeighbours, AllPairsWithRoundedEndsHolesAndContact) {
    const Shape line = Line{{-500, 0}, {500, 0}, 25};
    const Shape arc = Arc{{0, 500}, {-200, 500}, {200, 500}, false, 15};
    const Shape pad = Circle{{0, 100}, 25};
    const Shape region = Area::rectangle({-150, 200}, {150, 250});
    const Shape shapes[]{line, arc, pad, region};
    const int expected[][4] = {{0, 260, 50, 175}, {260, 0, 160, 35}, {50, 160, 0, 75}, {175, 35, 75, 0}};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            const auto gap = distance(shapes[i], shapes[j]);
            EXPECT_DOUBLE_EQ(gap.nm, expected[i][j]) << i << " to " << j;
            EXPECT_NEAR(std::hypot(gap.first.x - gap.second.x, gap.first.y - gap.second.y), gap.nm, 1.5);
        }
    }
    const auto nearest = distance(line, arc);
    EXPECT_EQ(nearest.first, (Point{0, 25}));
    EXPECT_EQ(nearest.second, (Point{0, 285}));
    const auto frame = Area::rectangle({-200, -200}, {200, 200}).subtract(Area::rectangle({-50, -50}, {50, 50}));
    EXPECT_EQ(distance(frame, Circle{{}, 10}).nm, 40);
    EXPECT_EQ(distance(frame, Circle{{0, 100}, 10}).nm, 0);
    EXPECT_EQ(distance(line, Line{{510, 0}, {800, 0}, 5}).nm, 0);
    EXPECT_EQ(distance(line, Line{{100, -100}, {100, 200}, 5}).nm, 0);
    EXPECT_EQ(distance(arc, Line{{0, 250}, {0, 500}, 0}).nm, 0);
    const Arc upper{{}, {100, 0}, {-100, 0}, false, 2};
    EXPECT_EQ(distance(upper, Circle{{0, -100}, 0}).nm, std::sqrt(20000.0) - 2);
    EXPECT_EQ(distance(upper, Arc{{0, 250}, {100, 250}, {-100, 250}, true, 3}).nm, 45);
    EXPECT_EQ(distance(upper, Arc{{0, 150}, {100, 150}, {-100, 150}, true, 3}).nm, 0);
    EXPECT_EQ(distance(upper, Arc{{}, {50, 0}, {50, 0}, true, 3}).nm, 45);
    EXPECT_EQ(distance(upper, Arc{{}, {-100, 0}, {100, 0}, true, 3}).nm, 0);
    EXPECT_TRUE(std::isinf(distance(upper, Area{}).nm));
    EXPECT_THROW(distance(upper, Circle{{kLimit, 0}, 1}), std::out_of_range);
    EXPECT_THROW(distance(upper, Arc{{}, {20, 0}, {0, 30}, true, 0}), std::invalid_argument);
}

TEST(PlanarNeighbours, TheLastBitOfAWholeNanometreLimit) {
    // Squared lengths N²+1 and N²-1, both rounded to N² as doubles.
    constexpr Length n = 800'000'001;
    const Shape dot = Circle{{}, 0};
    EXPECT_GT(distance(dot, Circle{{n, 1}, 0}).nm, static_cast<double>(n));
    EXPECT_LT(distance(dot, Circle{{n - 1, 40'000}, 0}).nm, static_cast<double>(n));
    EXPECT_EQ(distance(dot, Circle{{n, 0}, 0}).nm, static_cast<double>(n));
    const Shape almost = Circle{{n, 1}, n / 8};
    EXPECT_GT(distance(Circle{{}, n - n / 8 - 1}, almost).nm, 1);
    // A long line tipped by one nm brings its perpendicular just inside.
    const Shape tipped = Line{{0, n}, {kLimit, n - 1}, 0};
    EXPECT_LT(distance(dot, tipped).nm, static_cast<double>(n));
    EXPECT_GT(distance(dot, Line{{0, n + 1}, {kLimit, n}, 0}).nm, static_cast<double>(n));
    Neighbours index;
    index.put(1, Circle{{n, 1}, 0});
    index.put(2, Circle{{n - 1, 40'000}, 0});
    index.put(3, Circle{{n, 0}, 0});
    auto near = index.within(dot, n);
    ASSERT_EQ(near.size(), 2u);
    EXPECT_EQ(near[0].key, 2);
    EXPECT_EQ(near[1].key, 3);
}

TEST(PlanarNeighbours, RandomArcsAgainstPointsAlongBothCurves) {
    std::mt19937 gen(475);
    const auto random = [&] { return static_cast<Length>(gen() % 5001) - 2500; };
    for (int n = 0; n < 160; ++n) {
        const Point a{random(), random()}, b{random(), random()};
        const Length r = 100 + gen() % 1400, s = 100 + gen() % 1400;
        const Arc left{a, a + Point{r, 0}, a + Point{0, r}, n % 2 != 0, 9};
        const Arc right{b, b + Point{0, s}, b + Point{-s, 0}, n % 3 != 0, 11};
        double slow = 1e9;
        for (int i = 0; i <= 360; ++i) {
            const double angle = i * (left.clockwise ? -3 : 1) * std::numbers::pi / 720.0;
            const double x = a.x - b.x + r * std::cos(angle), y = a.y - b.y + r * std::sin(angle);
            double d = std::min(std::hypot(x, y - s), std::hypot(x + s, y));
            if ((x <= 0 && y >= 0) != right.clockwise) d = std::min(d, std::abs(std::hypot(x, y) - s));
            slow = std::min(slow, std::max(0.0, d - 20));
        }
        auto gap = distance(left, right);
        EXPECT_LE(gap.nm, slow + 1e-6);
        EXPECT_GE(gap.nm, slow - 10); // half the longest step is below 10 nm
        EXPECT_NEAR(gap.nm, distance(right, left).nm, 1e-7);
    }
}

TEST(PlanarNeighbours, TenThousandMovingPadsAgainstAllPairs) {
    std::mt19937 gen(801);
    const auto coord = [&] { return static_cast<Length>(gen() % (100 * kPerMm)); };
    const auto pad = [&] { return Circle{{coord(), coord()}, 1 + static_cast<Length>(gen() % kPerMm)}; };
    Neighbours index;
    std::vector<Circle> pads;
    for (int i = 0; i < 10000; ++i) {
        pads.push_back(pad());
        index.put(i, pads.back());
    }
    for (int i = 0; i < 100; ++i) {
        const int pos = 100 * i;
        index.remove(pos);
        pads[pos + 1] = pad();
        index.put(pos + 1, pads[pos + 1]);
        const Bounds room{{coord(), coord()}, {}};
        const Point end = room.low + Point{500'000, 800'000};
        const auto found = index.within(Bounds{room.low, end}, kPerMm);
        std::vector<std::pair<double, int>> expected;
        for (int j = 0; j < 10000; ++j) {
            if (j % 100 == 0 && j <= pos) continue;
            const auto& [p, r] = pads[j];
            const auto x = std::max({room.low.x - p.x, p.x - end.x, Length{0}});
            const auto y = std::max({room.low.y - p.y, p.y - end.y, Length{0}});
            const double d = std::max(0.0, std::hypot(x, y) - static_cast<double>(r));
            if (d <= kPerMm) expected.emplace_back(d, j);
        }
        std::ranges::sort(expected);
        ASSERT_EQ(found.size(), expected.size());
        for (size_t k = 0; k < found.size(); ++k) {
            EXPECT_EQ(found[k].key, expected[k].second);
            EXPECT_NEAR(found[k].gap.nm, expected[k].first, 1e-6);
        }
    }
}

} // namespace
} // namespace bl::planar
