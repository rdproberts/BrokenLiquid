#include "bench/AlongFixture.h"
#include "route/Bundle.h"

#include <algorithm>
#include <gtest/gtest.h>
#include <random>

namespace bl::route {
namespace {
Guide at(double x, double y = 0, double z = 0) {
    return {{x, y, z}};
}

TEST(RouteAlong, ExhaustivePathsAndFillOnTwoHundredNetworks) {
    std::mt19937 rng(6218);
    for (int trial = 0; trial < 200; ++trial) {
        std::vector<Guide> points;
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 4; ++i)
                points.push_back(at(i * 40, j * 40));
        std::vector<Stretch> paths;
        std::vector<std::pair<int, int>> ends;
        auto edge = [&](int i, int j) {
            ends.emplace_back(i, j);
            auto use = rng() % 7 == 0 ? Use::Preferred : Use::Normal;
            paths.push_back({points[i], points[j], 1. + rng() % 4, use});
        };
        for (int i = 0; i < 3; ++i) {
            edge(i, i + 1);
            edge(i + 4, i + 5);
        }
        for (int i = 0; i < 4; ++i)
            if (rng() % 2 || i == 1)
                edge(i, i + 4);
        std::vector<Lead> wires(6, {points.front(), points.back(), 1, 2});
        auto result = along(paths, wires);
        std::vector<std::vector<double>> loads(paths.size());
        for (auto& trip : result.courses) {
            double best = 1e9;
            auto walk = [&](auto&& self, int current, int seen, double cost) -> void {
                if (current == 7) {
                    best = std::min(best, cost);
                    return;
                }
                seen |= 1 << current;
                for (size_t i = 0; i < ends.size(); ++i) {
                    auto [a, b] = ends[i];
                    if (current != a && current != b)
                        continue;
                    int next = a + b - current;
                    if (seen & (1 << next))
                        continue;
                    auto test = loads[i];
                    test.push_back(1);
                    if (bundleDiameter(test) > paths[i].limit + 1e-6)
                        continue;
                    self(self, next, seen, cost + (paths[i].use == Use::Preferred ? 20. : 40.));
                }
            };
            walk(walk, 0, 0, 0);
            if (best == 1e9) {
                EXPECT_FALSE(trip.problem.empty());
                continue;
            }
            ASSERT_TRUE(trip.problem.empty()) << trial;
            EXPECT_NEAR(trip.cost, best, 1e-7);
            Vector p = points[0].point;
            for (auto& s : trip.way) {
                ASSERT_LT(s.edge, paths.size());
                auto& e = paths[s.edge];
                EXPECT_TRUE(p.isApprox(on(e, s.from).point));
                p = on(e, s.to).point;
                loads[s.edge].push_back(1);
                EXPECT_LE(bundleDiameter(loads[s.edge]), e.limit + 1e-6);
            }
            EXPECT_TRUE(p.isApprox(points[7].point));
        }
        for (size_t i = 0; i < paths.size(); ++i)
            EXPECT_DOUBLE_EQ(result.occupied[i], bundleDiameter(loads[i]));
    }
}

TEST(RouteAlong, ClipRemovedLocksAndNoWay) {
    auto a = at(0), b = at(50), c = at(100), d = at(50, 30);
    std::vector<Stretch> paths{{a, b, 2}, {b, c, 2}, {a, d, 2}, {d, c, 2}};
    std::vector<Lead> wires(3, {a, c, 1, 2});
    auto first = along(paths, wires);
    EXPECT_EQ(first.courses[0].way, first.courses[1].way);
    EXPECT_NE(first.courses[0].way, first.courses[2].way);
    wires[2].previous = first.courses[2].way;
    wires[2].use = Use::Locked;
    paths[0].use = Use::Forbidden;
    auto second = along(paths, wires);
    EXPECT_EQ(second.courses[2].way, first.courses[2].way);
    EXPECT_EQ(second.courses[0].way, first.courses[2].way);
    EXPECT_FALSE(second.courses[1].problem.empty());
    paths[0].use = Use::Normal;
    paths[2].use = Use::Locked;
    wires[2].use = Use::Normal;
    EXPECT_EQ(along(paths, wires).courses[2].way, wires[2].previous);
    wires.resize(1);
    paths = {{a, d, 2}, {d, c, 2}};
    EXPECT_GT(along(paths, wires).courses[0].length, 100);
    paths.pop_back();
    EXPECT_FALSE(along(paths, wires, 3, 0).courses[0].problem.empty());
}

TEST(RouteAlong, ProjectionsIntersectionsAndBendSpace) {
    std::vector<Stretch> paths{{at(0), at(100), 4}};
    std::vector<Lead> wires{{at(20, 20), at(80, 20), 1, 5}};
    auto routed = along(paths, wires);
    ASSERT_EQ(routed.courses.front().way.size(), 1);
    EXPECT_NEAR(routed.courses[0].cost, 60 + 40 * std::sqrt(8.), 1e-8);
    EXPECT_NEAR(routed.courses[0].way[0].from, .2 + .2 / std::sqrt(8.), 1e-8);
    EXPECT_NEAR(routed.courses[0].way[0].to, .8 - .2 / std::sqrt(8.), 1e-8);
    EXPECT_NEAR(along(paths, wires, 3, 20).courses[0].cost, 180, 1e-8);
    EXPECT_FALSE(along(paths, wires, 3, 10).courses.front().problem.empty());
    paths.push_back({at(50, -10), at(50, 10), 4});
    wires = {{at(0), at(50, 10), 1, 5}};
    EXPECT_NEAR(along(paths, wires).courses[0].cost, 60, 1e-8);
    wires[0].radius = 20;
    EXPECT_FALSE(along(paths, wires).courses[0].problem.empty());
    paths.push_back({at(0), at(50, 10), 4, Use::Preferred});
    EXPECT_EQ(along(paths, wires).courses[0].way.size(), 1);
}

TEST(RouteAlong, StraightWhereThePathsAreALongerWay) {
    // Pins 10 mm apart, 50 mm beside the guide: 3 * 10 against at least 3 * 100.
    std::vector<Stretch> paths{{at(0), at(100), 4}};
    std::vector<Lead> wires{{at(45, 50), at(55, 50), 1, 5}, {at(0, 5), at(100, 5), 1, 1}};
    const auto routed = along(paths, wires);
    EXPECT_TRUE(routed.courses[0].problem.empty());
    EXPECT_TRUE(routed.courses[0].way.empty());
    EXPECT_NEAR(routed.courses[0].cost, 30, 1e-9);
    EXPECT_NEAR(routed.courses[0].length, 10, 1e-9);
    EXPECT_FALSE(routed.courses[1].way.empty());
    EXPECT_DOUBLE_EQ(routed.occupied[0], 1) << "one wire only";
    // No room is no reason to leave the paths in silence.
    paths[0].limit = .5;
    EXPECT_FALSE(along(paths, wires).courses[0].problem.empty());
}

TEST(RouteAlong, LargeModel) {
    auto model = bench::loomPaths();
    auto result = along(model.paths, model.wires);
    EXPECT_TRUE(bench::allAlong(result));
    auto again = along(model.paths, model.wires);
    for (size_t i = 0; i < model.wires.size(); ++i)
        EXPECT_EQ(again.courses[i].way, result.courses[i].way);
}
} // namespace
} // namespace bl::route
