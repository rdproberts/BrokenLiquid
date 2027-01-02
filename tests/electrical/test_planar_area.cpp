#include "planar/Area.h"
#include "spikes/copper/Fixture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <random>

namespace bl::planar {
namespace {

TEST(PlanarArea, TrialAndTrackBatch) {
    const copper::Pour trial;
    const auto fill = trial.fill();
    EXPECT_EQ(fill.area(), static_cast<double>(trial.reference()));
    EXPECT_EQ(fill, trial.board.subtract(Area::join(trial.obstacles)));
    const copper::Pour mixed(true);
    const double expected = mixed.lineSum();
    EXPECT_NEAR(mixed.fill().area(), expected, 1e-6 * expected);
    const auto tracks = copper::tracks();
    EXPECT_TRUE(copper::correctTracks(Area::join(tracks)));
}

TEST(PlanarArea, SharedBordersIslandsAndHoles) {
    const auto box = Area::rectangle({0, 0}, {10, 10});
    const auto adjacent = Area::rectangle({10, 0}, {20, 10});
    EXPECT_EQ(box.joined(adjacent), Area::rectangle({0, 0}, {20, 10}));
    EXPECT_TRUE(box.intersect(adjacent).empty());
    const auto touching = Area::rectangle({10, 10}, {20, 20});
    EXPECT_EQ(box.joined(touching).rings().size(), 2u);
    EXPECT_EQ(box.distance(touching), 0);
    const auto hole = Area::rectangle({2, 2}, {8, 8});
    const auto rim = box.subtract(hole);
    EXPECT_FALSE(rim.contains({4, 5}));
    EXPECT_TRUE(rim.contains({2, 5}));
    const auto island = Area::rectangle({4, 4}, {6, 6});
    EXPECT_EQ(rim.distance(island), 2);
    EXPECT_EQ(rim.joined(island).area(), 68);
    EXPECT_EQ(rim.joined(hole), box);
    EXPECT_TRUE(rim.offset(-2).empty());
    EXPECT_EQ(box.offset(2, Corner::Square).area(), 196);
    EXPECT_EQ(box.offset(2, Corner::Cut).area(), 188);
    EXPECT_TRUE(box.offset(-6).empty());
}

TEST(PlanarArea, NormalFormAndRounding) {
    const Area box({{0, 10}, {10, 10}, {10, 0}, {5, 0}, {5, 0}, {0, 0}, {0, 10}});
    EXPECT_EQ(box, Area::rectangle({0, 0}, {10, 10}));
    EXPECT_TRUE(Area::clean(std::array{box.rings().front(), box.rings().front()}).empty());
    EXPECT_TRUE(Area({{0, 0}, {1, 1}, {2, 2}}).empty());
    const Area bow({{0, 0}, {10, 10}, {0, 10}, {10, 0}});
    ASSERT_EQ(bow.rings().size(), 2u);
    EXPECT_EQ(bow.area(), 50);
    for (const Length sign : {-1, 1}) {
        Ring crossing{{0, 0}, {5 * sign, 5 * sign}, {0, 5 * sign}, {5 * sign, 0}};
        const Area area(crossing);
        std::reverse(crossing.begin(), crossing.end());
        EXPECT_EQ(area, Area(crossing));
        ASSERT_EQ(area.rings().size(), 2u);
        for (const auto& ring : area.rings()) {
            const Length middle = sign > 0 ? 3 : -2; // of the cell from half below to half above
            EXPECT_NE(std::ranges::find(ring, Point{middle, middle}), ring.end());
        }
    }
}

TEST(PlanarArea, LargeProductsAndBadInput) {
    const auto m = kLimit;
    const Area a({{-m, -m}, {m, m}, {-m, m}});
    const Area b({{-m, m}, {m, -m}, {m, m}});
    EXPECT_EQ(a.intersect(b).area(), 1e18);
    EXPECT_EQ(a.joined(b).area(), 3e18);
    EXPECT_EQ(a.exclusiveOr(b).area(), 2e18);
    EXPECT_EQ(a.distance(b), 0);
    EXPECT_THROW(Area::rectangle({1, 0}, {2, 5}, 1), std::invalid_argument);
    EXPECT_THROW(Area::circle({}, 0), std::invalid_argument);
    EXPECT_THROW(Area::circle({m, 0}, 2), std::out_of_range);
    EXPECT_THROW(Area::track({m + 1, 0}, {}, 2), std::out_of_range);
    EXPECT_THROW(Area::arcTrack({}, {10, 0}, {1, 0}, false, 2), std::invalid_argument);
}

TEST(PlanarArea, SlopingEdges) {
    std::mt19937 random(565);
    const auto triangle = [&] {
        const auto draw = [&]() -> Length { return random() % 10000; };
        return Area({{draw(), draw()}, {50000 + draw(), draw()}, {draw(), 60000 + draw()}});
    };
    for (int i = 0; i < 300; ++i) {
        SCOPED_TRACE(i);
        const auto a = triangle(), b = triangle();
        EXPECT_EQ(a.joined(b), b.joined(a));
        EXPECT_EQ(a.intersect(b), b.intersect(a));
        EXPECT_TRUE(a.subtract(a).empty());
        Area grown, closed;
        ASSERT_NO_THROW(grown = a.offset(2500));
        ASSERT_NO_THROW(closed = grown.offset(-2500));
        ASSERT_EQ(closed, a);
    }
}

TEST(PlanarArea, ChordsAndTracks) {
    const auto disk = Area::circle({}, kPerMm);
    EXPECT_NEAR(disk.area() / 1e12, std::numbers::pi, 0.0015);
    ASSERT_EQ(disk.rings().size(), 1u);
    for (auto p : disk.rings().front()) {
        EXPECT_NEAR(std::hypot(p.x, p.y), kPerMm, 2);
    }
    const auto line = Area::track({}, {10 * kPerMm, 0}, kPerMm);
    EXPECT_EQ(line.area(), disk.area() + 20e12);
    EXPECT_EQ(line, Area::track({10 * kPerMm, 0}, {}, kPerMm));
    const auto round = Area::rectangle({}, {4 * kPerMm, 4 * kPerMm}, kPerMm);
    EXPECT_EQ(round.area(), 12e12 + disk.area());
    const Point a{10 * kPerMm, 0}, b{0, 10 * kPerMm};
    const auto bend = Area::arcTrack({}, a, b, false, kPerMm);
    EXPECT_EQ(bend, Area::arcTrack({}, b, a, true, kPerMm));
    EXPECT_NEAR(bend.area() / 1e12, 11 * std::numbers::pi, 0.02);
    EXPECT_TRUE(bend.contains(a));
    EXPECT_FALSE(bend.contains({}));
    EXPECT_NEAR(Area::arcTrack({}, a, a, false, kPerMm).area() / 1e12, 40 * std::numbers::pi, 0.02);
}

TEST(PlanarArea, EndsRoundedFromOneCircleAreOnIt) {
    std::mt19937 random(181);
    for (int i = 0; i < 3000; ++i) {
        const double radius = 1e5 + random() % 50'000'000;
        const auto end = [&] {
            const double angle = random() % 100'000 * std::numbers::pi / 50'000;
            return Point{std::llround(radius * std::cos(angle)), std::llround(radius * std::sin(angle))};
        };
        const Point a = end(), b = end();
        ASSERT_NO_THROW(Area::arcTrack({}, a, b, i % 2 == 0, kPerMm / 10)) << i;
    }
}

// Whether edges of the outline cross. Compares all of them, with exact products. (A corner may touch a straight side:
// corners without a bend are dropped.)
bool crossesItself(const Area& area) {
    std::vector<std::pair<Point, Point>> all;
    for (const auto& ring : area.rings()) {
        for (size_t i = 0; i < ring.size(); ++i) all.emplace_back(ring[i], ring[(i + 1) % ring.size()]);
    }
    const auto side = [](Point a, Point b, Point p) { // differences of the shapes below fit easily
        const Length d = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        return (d > 0) - (d < 0);
    };
    for (size_t i = 0; i < all.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            const auto& [a, b] = all[i];
            const auto& [c, d] = all[j];
            if (side(a, b, c) * side(a, b, d) < 0 && side(c, d, a) * side(c, d, b) < 0) {
                return true;
            }
        }
    }
    return false;
}

// Outlines that cross themselves and each other many times, among them bundles of edges that are nearly parallel.
TEST(PlanarArea, CrossingsOnTheGrid) {
    std::mt19937 random(2718);
    for (int sample = 0; sample < 1200; ++sample) {
        SCOPED_TRACE(sample);
        const Length size = std::array<Length, 6>{3, 12, 40, 1000, 100'000, 50'000'000}[sample % 6];
        const bool bundle = sample % 4 == 0;
        const auto shape = [&] {
            std::vector<Ring> rings(1 + random() % 2);
            for (auto& ring : rings) {
                for (int i = 3 + random() % 10; i > 0; --i) {
                    Point p{Length(random()) % (2 * size + 1) - size, Length(random()) % (2 * size + 1) - size};
                    if (bundle) p.y = p.x / 3 + Length(random() % 5) - 2;
                    ring.push_back(p);
                }
            }
            return Area::clean(rings);
        };
        const Area a = shape(), b = shape();
        const Area joined = a.joined(b), common = a.intersect(b);
        EXPECT_FALSE(crossesItself(a) || crossesItself(joined) || crossesItself(common));
        EXPECT_EQ(joined, b.joined(a));
        EXPECT_EQ(common, b.intersect(a));
        EXPECT_EQ(Area::clean(a.rings()), a);
        EXPECT_EQ(joined.joined({}), joined);
        EXPECT_TRUE(a.subtract(std::array{b, a}).empty());
        for (const Corner corner : {Corner::Round, Corner::Square, Corner::Cut}) {
            const Area grown = a.offset(size / 3 + 1, corner);
            EXPECT_GE(grown.area(), a.area());
            if (sample % 10 == 0) EXPECT_FALSE(crossesItself(grown));
        }
    }
}

// Places near and far, against their distance to the outline measured one side at a time.
TEST(PlanarArea, GrowAndShrinkAgainstDistances) {
    std::mt19937 random(31415);
    constexpr Length size = 100'000;
    const auto place = [&](Length reach) {
        return Point{Length(random()) % (2 * reach + 1) - reach, Length(random()) % (2 * reach + 1) - reach};
    };
    for (int sample = 0; sample < 400; ++sample) {
        SCOPED_TRACE(sample);
        Ring ring;
        for (int i = 3 + random() % 14; i > 0; --i) {
            ring.push_back(place(size));
            if (sample % 2) ring.back().y = ring.back().x / 3 + Length(random() % 5) - 2;
        }
        const Area a(ring);
        const Length by = 1000 + random() % size;
        const Area grown = a.offset(by), shrunk = a.offset(-by);
        for (int i = 0; i < 40 && !a.empty(); ++i) {
            const Point p = place(2 * size);
            double near = 1e300;
            for (const auto& r : a.rings()) {
                for (size_t k = 0; k < r.size(); ++k) {
                    const Point u = r[k], v = r[(k + 1) % r.size()] - u, q = p - u;
                    const double along = double(q.x * v.x + q.y * v.y) / double(v.x * v.x + v.y * v.y);
                    const double t = std::clamp(along, 0.0, 1.0);
                    near = std::min(near, std::hypot(double(q.x) - t * double(v.x), double(q.y) - t * double(v.y)));
                }
            }
            if (std::abs(near - double(by)) < 600) continue; // chords are up to 500 nm inside the arc
            const bool inside = a.contains(p);
            EXPECT_EQ(grown.contains(p), inside || near < double(by));
            EXPECT_EQ(shrunk.contains(p), inside && near > double(by));
        }
    }
}

// Splitting again and again until nothing crosses never got to an end here.
TEST(PlanarArea, NearlyParallelSidesEnd) {
    const Area a({{3639, 99392}, {-52096, -88280}, {62942, -25403}, {28966, 908}, {-52048, -47028},
                  {-201, -40719}, {-99755, 44462}, {-91430, 89241}, {-27924, 59365}, {-57828, -6535}});
    Area grown;
    ASSERT_NO_THROW(grown = a.offset(28687, Corner::Square));
    EXPECT_GT(grown.area(), a.area());
    EXPECT_FALSE(crossesItself(grown));
}

// Integer grid cells are either wholly covered or wholly outside these orthogonal inputs.
// The reference counts cells directly and has no polygon operations.
TEST(PlanarArea, RandomShapesAgainstCellCounts) {
    std::mt19937 random(0x5eed);
    for (int sample = 0; sample < 2500; ++sample) {
        SCOPED_TRACE(sample);
        const auto point = [&]() -> Point {
            return {static_cast<Length>(random() % 14), static_cast<Length>(random() % 14)};
        };
        const Point p = point(), q = point(), s = point() + Point{4, 4}, t = point() + Point{1, 1};
        const auto a = Area({p, p + Point{s.x, 0}, p + Point{s.x, 2}, p + Point{2, 2},
                             p + Point{2, s.y}, p + Point{0, s.y}});
        const auto b = Area::rectangle(q, q + t);
        int both = 0, either = 0, only = 0, grown = 0;
        for (int y = -2; y < 33; ++y) {
            for (int x = -2; x < 33; ++x) {
                const auto el = [&](int d) {
                    return x >= p.x - d && y >= p.y - d && x < p.x + s.x + d && y < p.y + s.y + d &&
                           (x < p.x + 2 + d || y < p.y + 2 + d);
                };
                const bool inB = x >= q.x && y >= q.y && x < q.x + t.x && y < q.y + t.y;
                both += el(0) && inB;
                either += el(0) || inB;
                only += el(0) && !inB;
                grown += el(2);
            }
        }
        const auto joined = a.joined(b);
        EXPECT_EQ(joined.area(), either);
        EXPECT_EQ(a.intersect(b).area(), both);
        EXPECT_EQ(a.subtract(b).area(), only);
        EXPECT_EQ(a.exclusiveOr(b).area(), either - both);
        EXPECT_EQ(joined, b.joined(a));
        EXPECT_TRUE(a.subtract(a).empty());
        const auto big = a.offset(2, Corner::Square);
        EXPECT_EQ(big.area(), grown);
        EXPECT_TRUE(a.subtract(big.offset(-2, Corner::Square)).empty());
    }
}

} // namespace
} // namespace bl::planar
