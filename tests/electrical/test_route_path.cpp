#include "spikes/route-shape/Trial.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <numbers>
#include <random>

namespace bl::route {
namespace {

constexpr double pi = std::numbers::pi;
const Vector x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};

Path routeOf(std::initializer_list<Guide> pins, Style style = Style::Smooth, double radius = 0) {
    return fit(std::span(pins.begin(), pins.size()), style, radius);
}

TEST(RoutePath, LengthAndStation) {
    for (auto style : {Style::Smooth, Style::Straight}) {
        const auto path = routeOf({{{1, 2, 3}}, {{4, 6, 15}}}, style, 100);
        ASSERT_EQ(path.spans.size(), 1u);
        EXPECT_DOUBLE_EQ(path.length, 13);
        EXPECT_LT((path.at(6.5).point - Vector(2.5, 4, 9)).norm(), 1e-8);
        EXPECT_DOUBLE_EQ(path.nearest({1, 2, 3}).distance, 0);
        EXPECT_NEAR(path.nearest({3, 2, 3}).distance, 6. / 13, 1e-8);
        EXPECT_TRUE(std::isinf(path.tightest.radius));
        EXPECT_TRUE(path.tight.empty());
        EXPECT_EQ(path.polyline(0.01).size(), 2u);
    }
}

TEST(RoutePath, BendsAndInsufficientRoom) {
    const auto path = routeOf({{{0, 0, 0}}, {{20, 0, 0}}, {{20, 20, 0}}}, Style::Straight, 5);
    ASSERT_EQ(path.spans.size(), 3u);
    EXPECT_NEAR(path.length, 30 + pi * 2.5, 1e-8);
    EXPECT_NEAR(path.turning, pi / 2, 1e-8);
    EXPECT_NEAR(path.tightest.radius, 5, 1e-8);
    EXPECT_NEAR(path.at(15).radius, 5, 1e-8);
    EXPECT_NEAR(path.nearest({20, 0, 3}).distance, path.length / 2, 1e-7);
    const auto shortRun = routeOf({{{0, 0, 0}}, {{20, 0, 0}}, {{20, 6, 0}}, {{40, 6, 0}}}, Style::Straight, 5);
    EXPECT_EQ(shortRun.tight.size(), 2u);
    EXPECT_NEAR(shortRun.tightest.radius, 3, 1e-8);
    EXPECT_NEAR(shortRun.at(shortRun.tightest.distance).radius, 3, 1e-8);
    const auto arc = routeOf({{x * 20, y}, {y * 20, x}}, Style::Smooth, 25);
    ASSERT_EQ(arc.tight.size(), 1u);
    EXPECT_NEAR(arc.length, 10 * pi, 1e-8);
    EXPECT_NEAR(arc.at(arc.length / 2).radius, 20, 1e-8);
    EXPECT_NEAR(arc.turning, arc.leastTurning, 1e-7);
    EXPECT_LT((arc.nearest({30, 30, 5}).point - (x + y).normalized() * 20).norm(), 1e-7);
    for (const auto& p : arc.polyline(0.01)) EXPECT_NEAR(p.norm(), 20, 1e-8);
}

TEST(RoutePath, RoomForTheRequestedRadius) {
    const auto offset = routeOf({{{0, 0, 0}, x}, {{60, 20, 0}, -x}}, Style::Smooth, 50);
    EXPECT_NEAR(offset.tightest.radius, 50, 1e-8);
    EXPECT_TRUE(offset.tight.empty());
    EXPECT_LT((offset.at(offset.length / 2).point - Vector(30, 10, 0)).norm(), 1e-8);
    const auto corner = routeOf({{{0, 0, 0}}, {{100, 0, 0}}, {{100, 100, 0}}}, Style::Smooth, std::sqrt(5000.));
    EXPECT_TRUE(corner.tight.empty()) << corner.tightest.radius;
    EXPECT_NEAR(corner.tightest.radius, std::sqrt(5000.), 1e-6);
}

TEST(RoutePath, Helix) {
    std::vector<Guide> guides;
    for (int i = 0; i <= 96; ++i) {
        const double a = 4 * pi * i / 96;
        const Vector v{-30 * std::sin(a), 30 * std::cos(a), 4};
        guides.push_back({{30 * std::cos(a), 30 * std::sin(a), 4 * a}, i == 96 ? -v : v});
    }
    const auto path = fit(guides, Style::Smooth, 25);
    const double length = 4 * pi * std::hypot(30., 4.);
    EXPECT_NEAR(path.length, length, length * 0.001);
    EXPECT_NEAR(path.tightest.radius, 30 + 16. / 30, 0.2);
    EXPECT_NEAR(path.turning, 4 * pi * 30 / std::hypot(30., 4.), 0.002);
    EXPECT_TRUE(path.tight.empty());
    EXPECT_LT((path.at(path.length / 2).point - guides[48].point).norm(), 1e-5);
}

TEST(RoutePath, DirectedPinsAndClip) {
    for (auto style : {Style::Smooth, Style::Straight}) {
        const auto p = routeOf({{{0, 0, 0}, x, 8}, {{40, 10, 0}, x, 3}, {{90, 40, 10}, -y, 6}}, style, 4);
        EXPECT_LT((p.at(0).tangent - x).norm(), 1e-10);
        EXPECT_LT((p.at(8).point - 8 * x).norm(), 1e-8);
        EXPECT_LT((p.at(p.length).tangent - y).norm(), 1e-10);
        EXPECT_LT((p.at(p.length - 6).point - Vector(90, 34, 10)).norm(), 1e-7);
        auto clip = p.nearest({40, 10, 0});
        EXPECT_LT((clip.point - Vector(40, 10, 0)).norm(), 1e-7);
        EXPECT_LT((clip.tangent - x).norm(), 1e-7);
        EXPECT_LT((p.at(clip.distance - 3).point - Vector(37, 10, 0)).norm(), 1e-7);
        EXPECT_LT((p.at(clip.distance + 3).point - Vector(43, 10, 0)).norm(), 1e-7);
    }
}

TEST(RoutePath, InteriorBendAndClosestPoint) {
    const auto check = [](const Path& p, const Vector& q) {
        double closest = 1e6, radius = 1e6;
        for (const auto& s : p.spans) {
            for (int i = 0; i <= 2000; ++i) {
                const auto sample = s.at(double(i) / 2000);
                closest = std::min(closest, (q - sample.point).norm());
                radius = std::min(radius, sample.radius);
            }
        }
        EXPECT_NEAR((q - p.nearest(q).point).norm(), closest, 1e-4);
        EXPECT_NEAR(p.tightest.radius, radius, 1e-3);
        EXPECT_NEAR(p.at(p.tightest.distance).radius, p.tightest.radius, 1e-5);
        const auto points = p.polyline(0.005);
        for (size_t i = 1; i < points.size(); ++i) {
            const Vector mid = (points[i] + points[i - 1]) / 2;
            EXPECT_LE((mid - p.nearest(mid).point).norm(), 0.005);
        }
    };
    const auto curve = routeOf({{{0, 0, 0}, x}, {{50, 40, 10}, -z}}, Style::Smooth, 8);
    ASSERT_EQ(curve.spans.size(), 1u);
    EXPECT_EQ(curve.spans.front().kind, Span::Cubic);
    EXPECT_TRUE(curve.tight.empty());
    check(curve, {35, 10, -2});
    const auto bends = routeOf({{{0, 0, 0}, x}, {{50, 40, 10}, -z}}, Style::Smooth, 100);
    EXPECT_FALSE(bends.tight.empty());
    EXPECT_GT(bends.tightest.radius, curve.tightest.radius);
    check(bends, {35, 10, -2});
    // The first pin faces away: its bend goes past half way round.
    const auto around = routeOf({{{0, 0, 0}, -x}, {{100, 0, 0}, y}}, Style::Smooth, 20);
    ASSERT_GT(around.spans.front().angle, pi * 1.05);
    for (const Vector& q : {Vector(0, -30, 5), Vector(-40, 5, 0), Vector(130, 0, 0), Vector(110, -30, 3), Vector(100, 30, 0)}) check(around, q);
}

TEST(RoutePath, SeededPathsProgressAndChangeContinuously) {
    std::mt19937 random(72501);
    std::uniform_real_distribution<double> offset(-12, 12);
    for (int trial = 0; trial < 100; ++trial) {
        std::vector<Guide> guides;
        for (int i = 0; i < 8; ++i) guides.push_back({{40. * i, offset(random), offset(random)}});
        auto moved = guides;
        moved[3].point.z() += 0.001;
        const auto a = fit(guides, Style::Smooth, 8);
        const auto b = fit(moved, Style::Smooth, 8);
        EXPECT_TRUE(std::isfinite(a.length) && std::isfinite(a.turning) && std::isfinite(a.tightest.radius));
        EXPECT_GE(a.turning + 1e-6, a.leastTurning);
        EXPECT_LE(a.turning, 2.5 * a.leastTurning);
        const auto line = a.polyline(0.1);
        for (size_t i = 1; i < line.size(); ++i) ASSERT_GT(line[i].x(), line[i - 1].x());
        EXPECT_NEAR(a.length, b.length, 0.01);
        for (int i = 1; i < 10; ++i) {
            EXPECT_LT((a.at(a.length * i / 10).point - b.at(b.length * i / 10).point).norm(), 0.05);
        }
    }
}

TEST(RoutePath, StraightExitsMeetAndPinsMayFaceAway) {
    const auto line = routeOf({{x, x, 4}, {11 * x, -x, 6}});
    EXPECT_DOUBLE_EQ(line.length, 10);
    EXPECT_DOUBLE_EQ(line.turning, 0);
    for (const auto& end : {Vector(x), Vector(-x)}) {
        const auto path = routeOf({{x, -x}, {101 * x, end}}, Style::Smooth, 5);
        EXPECT_LT((path.at(0).tangent + x).norm(), 1e-10);
        EXPECT_LT((path.at(path.length).tangent + end).norm(), 1e-10);
        EXPECT_GT(path.tightest.radius, 0);
        EXPECT_TRUE(path.tight.empty());
    }
}

TEST(RoutePath, PinsFacingAnywhereKeepTheRadius) {
    for (auto style : {Style::Smooth, Style::Straight}) {
        for (const double radius : {10., 20.}) {
            for (const double degrees : {30., 60., 75., 90., 105., 120., 135., 150., 165., 179.9, 180.}) {
                const double a = degrees * pi / 180;
                const Vector out{std::cos(a), std::sin(a), 0};
                for (const Vector& in : {Vector(-x), Vector(-std::cos(a), std::sin(a), 0), Vector(-std::cos(a), 0, std::sin(a))}) {
                    const auto path = routeOf({{Vector::Zero(), out}, {100 * x, in}}, style, radius);
                    EXPECT_TRUE(path.tight.empty()) << degrees << " degrees, radius " << path.tightest.radius;
                    EXPECT_LT((path.at(0).tangent - out).norm(), 1e-9);
                    EXPECT_LT((path.at(path.length).tangent + in).norm(), 1e-9);
                    EXPECT_LT((path.at(path.length).point - 100 * x).norm(), 1e-9);
                    EXPECT_LT(path.turning, path.leastTurning + (style == Style::Smooth ? pi / 2 : pi)) << degrees;
                    EXPECT_LT(path.length, 300) << degrees;
                }
            }
        }
    }
    // Where there is no room it is said, and the bend is still as wide as it can be.
    const auto close = routeOf({{Vector::Zero(), -x}, {10 * x, -x}}, Style::Smooth, 20);
    ASSERT_FALSE(close.tight.empty());
    EXPECT_NEAR(close.tightest.radius, 5, 1e-6);
}

TEST(RoutePath, PinsAtRandomAreRarelyTight) {
    std::mt19937 random(113);
    std::uniform_real_distribution<double> place(-100, 100);
    std::normal_distribution<double> heading;
    const auto anywhere = [&] { return Vector(heading(random), heading(random), heading(random)); };
    int tight = 0;
    for (int trial = 0; trial < 500; ++trial) {
        std::vector<Guide> guides;
        for (int i = 0; i < 4; ++i) guides.push_back({{place(random), place(random), place(random)}, anywhere(), 5.0 * (i % 2)});
        const auto path = fit(guides, Style::Smooth, 8);
        ASSERT_TRUE(std::isfinite(path.length) && std::isfinite(path.turning) && !std::isnan(path.tightest.radius));
        EXPECT_GE(path.turning + 1e-6, path.leastTurning);
        for (const auto& g : guides) ASSERT_LT((path.nearest(g.point).point - g.point).norm(), 1e-6);
        tight += !path.tight.empty();
    }
    EXPECT_LT(tight, 25); // two pins next to each other, in each other's way
}

TEST(RoutePath, InvalidInput) {
    EXPECT_THROW(routeOf({{x}}), std::invalid_argument);
    EXPECT_THROW(routeOf({{x}, {x}}), std::invalid_argument);
    EXPECT_THROW(routeOf({{x, Vector::Zero()}, {y}}), std::invalid_argument);
    EXPECT_THROW(routeOf({{x, y, -1}, {z}}), std::invalid_argument);
    EXPECT_THROW(routeOf({{x}, {Vector::Constant(NAN)}}), std::invalid_argument);
    EXPECT_THROW(routeOf({{x}, {y}}).polyline(0), std::invalid_argument);
}

TEST(RoutePath, TenClips) {
    for (bool moved : {false, true}) {
        const auto guides = trial::cable(0, moved);
        const auto path = fit(guides, Style::Smooth, trial::wanted);
        EXPECT_TRUE(path.tight.empty()) << path.tightest.radius;
        for (const auto& g : guides) EXPECT_LT((path.nearest(g.point).point - g.point).norm(), 1e-5);
        EXPECT_GE(path.turning + 1e-6, path.leastTurning);
        EXPECT_LT(path.turning, path.leastTurning * 2);
        RecordProperty(moved ? "radiusAfter" : "radiusBefore", std::to_string(path.tightest.radius));
        RecordProperty(moved ? "turnAfter" : "turnBefore", std::to_string(path.turning));
        RecordProperty(moved ? "boundAfter" : "boundBefore", std::to_string(path.leastTurning));
    }
}

TEST(RoutePath, MovedWires) {
    const double before = fit(trial::cable(0, false), Style::Smooth, trial::wanted).length;
    EXPECT_TRUE(trial::movedCleanly(trial::harness(true), before));
}

} // namespace
} // namespace bl::route
