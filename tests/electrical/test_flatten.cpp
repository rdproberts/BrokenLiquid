#include "spikes/flatten/Fixtures.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <numbers>
#include <random>

namespace bl::route::flat {
namespace {

double length(const Stroke& line) {
    double d = 0;
    for (size_t i = 1; i < line.points.size(); ++i) d += (line.points[i] - line.points[i - 1]).norm();
    return d;
}

// Independent all-pairs check. Separating axes for the rectangles and
// centre lines. Minimise over the four endpoints for non-crossing capsules.
struct Piece {
    Point a, b;
    double radius;
    std::string start, end;

    double distance(Point p) const {
        const Point unit = (b - a).normalized();
        const double d = std::clamp((p - a).dot(unit), 0., (b - a).norm());
        return (p - a - unit * d).norm();
    }

    bool meets(const Piece& other) const {
        if (start == other.start || start == other.end || end == other.start || end == other.end) {
            const bool first = start == other.start || start == other.end;
            const bool second = other.start == start || other.start == end;
            return (first ? b - a : a - b).normalized().dot((second ? other.b - other.a : other.a - other.b).normalized()) > 0.99999;
        }
        const auto separates = [](const Piece& p, const Piece& q) {
            const Point normal{p.a.y() - p.b.y(), p.b.x() - p.a.x()};
            const double first = normal.dot(q.a - p.a), last = normal.dot(q.b - p.a);
            return first * last > 0 || (first == 0 && last == 0);
        };
        if (!separates(*this, other) && !separates(other, *this)) return true;
        const double d = std::min({distance(other.a), distance(other.b), other.distance(a), other.distance(b)});
        return d < radius + other.radius + 0.99999;
    }
};

void check(const Harness& g, const Layout& layout, bool full = true) {
    ASSERT_EQ(layout.positions.size(), g.nodes.size());
    std::map<std::string, Point> centres = layout.positions, sizes;
    for (const auto& [id, node] : g.nodes) sizes[id] = node.size;
    std::vector<Piece> pieces;
    std::map<std::string, double> total;
    for (const auto& line : layout.lines) {
        const auto& edge = g.segments.at(line.segment);
        const auto end = line.to.empty() ? line.segment + "/" + line.from : line.to;
        if (line.to.empty()) {
            centres[end] = line.points.back();
            sizes[end] = Point::Constant(edge.diameter + 2);
        }
        ASSERT_LT((line.points.front() - centres.at(line.from)).norm(), 1e-6);
        ASSERT_LT((line.points.back() - centres.at(end)).norm(), 1e-6);
        if (full) EXPECT_NEAR(line.length, length(line), 0.001);
        total[line.segment] += line.length;
        const auto elbow = "bend/" + line.segment;
        for (size_t i = 1; i < line.points.size(); ++i) {
            pieces.push_back({line.points[i - 1], line.points[i], edge.diameter / 2, i == 1 ? line.from : elbow,
                              i + 1 == line.points.size() ? end : elbow});
        }
    }
    for (const auto& [id, edge] : g.segments) EXPECT_NEAR(total[id], edge.length, 0.001);
    for (const auto& [id, point] : centres) {
        const Point half = sizes.at(id) / 2;
        for (const auto& [other, q] : centres) {
            if (id >= other) continue;
            const Point space = (point - q).cwiseAbs() - half - sizes.at(other) / 2;
            ASSERT_GE(space.maxCoeff(), 0.99999) << id << " touches " << other;
        }
        for (const auto& p : pieces) {
            if (p.start == id || p.end == id) continue;
            const Point delta = (p.b - p.a) / 2, d = point - (p.a + p.b) / 2;
            const Point extent = half.array() + p.radius + 0.99999;
            if ((d.cwiseAbs().array() > (extent + delta.cwiseAbs()).array()).any()) continue;
            const Point n(-delta.y(), delta.x());
            ASSERT_GE(std::abs(n.dot(d)), n.cwiseAbs().dot(extent)) << id << " touches " << p.start << '-' << p.end;
        }
    }
    for (size_t i = 0; i < pieces.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            ASSERT_FALSE(pieces[i].meets(pieces[j])) << pieces[i].start << " and " << pieces[j].start;
        }
    }
}

TEST(RouteFlatten, FiveLooms) {
    for (int i = 0; i < 5; ++i) {
        SCOPED_TRACE(i);
        const auto g = trial::loom(i);
        const auto a = flatten(g), b = flatten(g);
        check(g, a);
        EXPECT_EQ(a.positions, b.positions);
        ASSERT_EQ(a.lines.size(), b.lines.size());
        for (size_t j = 0; j < a.lines.size(); ++j) EXPECT_EQ(a.lines[j].points, b.lines[j].points);
        EXPECT_EQ(std::ranges::count_if(a.lines, [](const auto& l) { return l.to.empty(); }), i == 3 ? 2 : 0);
        if (i == 0) EXPECT_NEAR(a.arrangement.at("B").angle, std::numbers::pi / 6, 1e-9);
    }
}

TEST(RouteFlatten, FiveHundredTrees) {
    std::mt19937 rng(200105);
    for (int t = 0; t < 500; ++t) {
        SCOPED_TRACE(t);
        Harness g;
        const int count = 4 + int(rng() % 18);
        g.trunk = {"0", "1"};
        std::vector<int> children(count);
        trial::plug(g, "0");
        for (int i = 1; i < count; ++i) {
            int parent = 0;
            if (i > 1) {
                do {
                    parent = 1 + int(rng() % (i - 1));
                } while (children[parent] >= 3);
            }
            ++children[parent];
            const auto id = std::to_string(i);
            trial::joint(g, id);
            trial::connect(g, "E" + id, std::to_string(parent), id, 42 + rng() % 120, int(rng() % 180) - 90, 1 + rng() % 5);
            g.segments.at("E" + id).start.z() = (int(rng() % 20) - 10) / 10.;
        }
        for (int i = 1; i < count; ++i) {
            if (!children[i]) trial::plug(g, std::to_string(i), 16 + rng() % 18, 10 + rng() % 9);
        }
        check(g, flatten(g));
    }
}

TEST(RouteFlatten, KeepAnglesAndBends) {
    auto g = trial::row(3);
    Options options;
    options.saved["P2"] = {std::numbers::pi / 2, Bend{0.45, 0.25}};
    const auto first = flatten(g, options);
    check(g, first);
    options.saved = first.arrangement;
    g.segments.at("P2").length += 25;
    const auto longer = flatten(g, options);
    check(g, longer);
    EXPECT_NEAR((longer.positions.at("P2") - first.positions.at("P2")).norm(), 25, 0.25);
    ASSERT_TRUE(longer.arrangement.at("P2").bend);
    EXPECT_DOUBLE_EQ(longer.arrangement.at("P2").bend->turn, 0.25);
    trial::plug(g, "NEW");
    trial::connect(g, "NEW", "T2", "NEW", 92, 90);
    const auto added = flatten(g, options);
    check(g, added);
    for (const auto& [id, p] : longer.positions) EXPECT_EQ(added.positions.at(id), p);
    EXPECT_NE(added.arrangement.at("NEW").angle, added.arrangement.at("P4").angle);
}

TEST(RouteFlatten, CompactPage) {
    const auto g = trial::loom(1);
    Options options;
    options.page = Point(270, 165);
    const auto drawing = flatten(g, options);
    check(g, drawing, false);
    EXPECT_TRUE(((drawing.high - drawing.low).array() <= options.page->array()).all());
    for (const auto& a : drawing.lines) {
        EXPECT_LT(length(a), a.length);
        for (const auto& b : drawing.lines) {
            if (a.length < b.length) EXPECT_LT(length(a), length(b));
        }
    }
    options.page = Point(10, 10);
    EXPECT_THROW(flatten(g, options), std::runtime_error);
}

TEST(RouteFlatten, InvalidAndLocked) {
    auto g = trial::row(2);
    Options options;
    options.saved["P2"] = {0};
    options.saved["T2"] = {0};
    EXPECT_THROW(flatten(g, options), std::runtime_error);
    g.segments.at("P2").length = 0;
    EXPECT_THROW(flatten(g), std::invalid_argument);
    g.segments.erase("P2");
    EXPECT_THROW(flatten(g), std::invalid_argument);
}

TEST(RouteFlatten, TwoHundredConnectors) {
    const auto g = trial::row(99);
    const auto layout = flatten(g);
    EXPECT_TRUE(trial::fullRow(layout));
    check(g, layout);
}

} // namespace
} // namespace bl::route::flat
