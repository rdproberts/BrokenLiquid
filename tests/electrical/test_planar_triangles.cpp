// Areas as triangles for drawing: they cover the area, all of it and nothing else.

#include "planar/Triangles.h"

#include <gtest/gtest.h>

#include <cmath>
#include <random>

namespace bl::planar {
namespace {

using Corners = std::vector<std::array<float, 2>>; // three after another

double sizeOf(const Corners& t) { // square mm
    double sum = 0.0;
    for (std::size_t i = 0; i + 2 < t.size(); i += 3) {
        sum += 0.5 * std::abs((double(t[i + 1][0]) - t[i][0]) * (double(t[i + 2][1]) - t[i][1]) - (double(t[i + 2][0]) - t[i][0]) * (double(t[i + 1][1]) - t[i][1]));
    }
    return sum;
}
bool covers(const Corners& t, double x, double y) {
    for (std::size_t i = 0; i + 2 < t.size(); i += 3) {
        int left = 0, right = 0;
        for (int k = 0; k < 3; ++k) {
            const auto &a = t[i + k], &b = t[i + (k + 1) % 3];
            const double side = (double(b[0]) - a[0]) * (y - a[1]) - (double(b[1]) - a[1]) * (x - a[0]);
            left += side > 0.0, right += side < 0.0;
        }
        if (left == 0 || right == 0) {
            return true;
        }
    }
    return false;
}
Corners trianglesOf(const Area& area) {
    Triangles made;
    addTriangles(area, made);
    Corners out;
    for (const std::uint32_t i : made.triangles) {
        out.push_back(made.corners.at(i));
    }
    return out;
}

} // namespace

TEST(PlanarTriangles, FewForWhatIsSimple) {
    const Corners square = trianglesOf(Area::rectangle({0, 0}, {10 * kPerMm, 5 * kPerMm}));
    EXPECT_EQ(square.size(), 6u);
    EXPECT_NEAR(sizeOf(square), 50.0, 0.01);
    EXPECT_TRUE(trianglesOf({}).empty());
    // A square hole: above, below, and one on each side.
    const Area frame = Area::rectangle({0, 0}, {10 * kPerMm, 10 * kPerMm}).subtract(Area::rectangle({4 * kPerMm, 4 * kPerMm}, {6 * kPerMm, 6 * kPerMm}));
    EXPECT_EQ(trianglesOf(frame).size(), 4u * 6);
    EXPECT_FALSE(covers(trianglesOf(frame), 5, 5));
}

TEST(PlanarTriangles, AConvexShapeIsAFan) {
    Triangles t;
    addConvex(std::vector<Point>{{0, 0}, {2 * kPerMm, 0}, {2 * kPerMm, kPerMm}, {0, kPerMm}}, t);
    Triangles twice = t;
    twice.add(t);
    EXPECT_EQ(t.triangles, (std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3}));
    EXPECT_EQ(twice.triangles, (std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7}));
    EXPECT_EQ(twice.corners[6], (std::array<float, 2>{2.0f, 1.0f}));
}

TEST(PlanarTriangles, CoverRandomAreasAndNothingElse) {
    std::mt19937 random(3);
    const auto number = [&](int from, int to) { return std::uniform_int_distribution<Length>(from, to)(random); };
    for (int round = 0; round < 40; ++round) {
        // Boards with discs, tracks and boxes taken out and put in, some of which touch in a corner.
        Area area = Area::rectangle({0, 0}, {20 * kPerMm, 20 * kPerMm}, number(0, 3) * kPerMm);
        for (int i = 0; i < 25; ++i) {
            const Point a{number(0, 20) * kPerMm, number(0, 20) * kPerMm}, b{number(0, 20'000'000), number(0, 20'000'000)};
            const Area other = i % 3 == 0 ? Area::circle(b, number(100'000, 3'000'000)) : i % 3 == 1 ? Area::track(a, b, number(50'000, 500'000))
                                                                                                     : Area::rectangle(a, a + Point{2 * kPerMm, 2 * kPerMm});
            area = i % 2 ? area.subtract(other) : area.joined(other);
        }
        const Corners t = trianglesOf(area);
        // Each piece reaches 0.2 um over its level side, so that no gap shows between two.
        double over = 0.0;
        for (std::size_t i = 0; i < t.size(); i += 3) {
            for (int k = 0; k < 3; ++k) {
                const auto &a = t[i + k], &b = t[i + (k + 1) % 3];
                over += a[1] == b[1] ? 0.0002 * std::abs(double(a[0]) - b[0]) : 0.0;
            }
        }
        EXPECT_NEAR(sizeOf(t) - over, area.area() / 1e12, 0.02) << round;
        for (int i = 0; i < 300; ++i) {
            const Point p{number(-1'000'000, 21'000'000), number(-1'000'000, 21'000'000)};
            const Area spot = Area::circle(p, 2'000);
            const bool inside = spot.subtract(area).empty(), outside = area.distance(spot) > 0.0;
            if (inside || outside) { // and not on the very edge
                EXPECT_EQ(covers(t, toMm(p.x), toMm(p.y)), inside) << round << ": " << p.x << ", " << p.y;
            }
        }
    }
}

} // namespace bl::planar
