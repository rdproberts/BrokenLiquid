// Sketch patterns (PLAN.md 12.1): copies in rows or round a centre, each held to its seed by the
// solver, so the seed's relations and dimensions shape every copy and the copies add no freedom.

#include "SketchFixtures.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>

using namespace bl::sketch;
using namespace bl::sketch::test;

namespace {

constexpr double kPi = std::numbers::pi;

P2 at(const Sketch& s, Id point) { return {s.point(point)->x, s.point(point)->y}; }

P2 turned(P2 p, double angle) {
    return {std::cos(angle) * p.x - std::sin(angle) * p.y, std::sin(angle) * p.x + std::cos(angle) * p.y};
}

void expectNear(P2 a, P2 b, double tol = 1e-6) {
    EXPECT_NEAR(a.x, b.x, tol);
    EXPECT_NEAR(a.y, b.y, tol);
}

// A 10 x 5 rectangle from the origin, fully defined: its four lines, then its two dimensions.
struct Rectangle {
    std::vector<Id> lines;
    Id width = 0, height = 0;
};
Rectangle rectangle(Sketch& s) {
    Rectangle r;
    const P2 c[4] = {{0, 0}, {10, 0}, {10, 5}, {0, 5}};
    for (int i = 0; i < 4; ++i) {
        r.lines.push_back(s.addLine(c[i].x, c[i].y, c[(i + 1) % 4].x, c[(i + 1) % 4].y));
    }
    for (int i = 0; i < 4; ++i) {
        s.addRelation(ConstraintType::Coincident, {s.curve(r.lines[i])->p2, s.curve(r.lines[(i + 1) % 4])->p1});
    }
    s.addRelation(ConstraintType::Horizontal, {r.lines[0]});
    s.addRelation(ConstraintType::Horizontal, {r.lines[2]});
    s.addRelation(ConstraintType::Vertical, {r.lines[1]});
    s.addRelation(ConstraintType::Vertical, {r.lines[3]});
    s.addRelation(ConstraintType::Coincident, {s.origin(), s.curve(r.lines[0])->p1});
    r.width = s.addDimension(ConstraintType::Distance, {r.lines[0]});
    r.height = s.addDimension(ConstraintType::Distance, {r.lines[1]});
    return r;
}

const PatternCopy& instance(const Pattern& p, int i, int j = 0) {
    for (const PatternCopy& c : p.copies) {
        if (c.i == i && c.j == j) {
            return c;
        }
    }
    static const PatternCopy none;
    ADD_FAILURE() << "no instance " << i << ", " << j;
    return none;
}

} // namespace

TEST(SketchPatterns, LinearFollowsTheSeed) {
    Sketch s;
    const Rectangle r = rectangle(s);
    ASSERT_EQ(solve(s).status, SketchStatus::FullyDefined);
    Pattern spec;
    spec.seeds = r.lines;
    spec.spacing = 15.0;
    spec.count = 4;
    const Id id = s.addPattern(spec);
    ASSERT_NE(id, 0);
    EXPECT_EQ(s.name(id), "LinearPattern1");
    const Pattern& p = *s.pattern(id);
    ASSERT_EQ(p.copies.size(), 3u);
    EXPECT_EQ(s.curves().size(), 16u);

    const SolveResult first = solve(s);
    EXPECT_TRUE(first.converged);
    EXPECT_EQ(first.status, SketchStatus::FullyDefined);
    EXPECT_EQ(first.dof, 0);
    EXPECT_TRUE(first.redundant.empty());
    EXPECT_TRUE(first.isDefined(instance(p, 3).items[2]));
    expectNear(at(s, s.curve(instance(p, 3).items[0])->p1), {45, 0});

    // A dimension of the seed shapes every copy; so does the pattern's spacing.
    s.constraint(r.width)->value = 12.0;
    ASSERT_TRUE(solve(s).converged);
    expectNear(at(s, s.curve(instance(p, 3).items[0])->p2), {57, 0});
    expectNear(at(s, s.curve(instance(p, 1).items[2])->p1), {27, 5});
    s.pattern(id)->spacing = 20.0;
    ASSERT_TRUE(solve(s).converged);
    expectNear(at(s, s.curve(instance(p, 3).items[0])->p1), {60, 0});
    EXPECT_EQ(findRegions(s).regions.size(), 4u);

    // Dragging a copy moves the seed, and so the rest, as far as the relations let it: here not at all.
    const Id corner = s.curve(instance(*s.pattern(id), 2).items[1])->p2;
    SolveOptions drag;
    drag.dragPoint = corner;
    drag.dragX = 100;
    drag.dragY = 100;
    solve(s, drag);
    expectNear(at(s, corner), {52, 5});
}

TEST(SketchPatterns, TwoDirectionsAlongALine) {
    Sketch s;
    const Id circle = s.addCircle(0, 0, 2);
    s.addRelation(ConstraintType::Coincident, {s.origin(), s.curve(circle)->center});
    const Id radius = s.addDimension(ConstraintType::Radius, {circle});
    const Id guide = s.addLine(0, 0, 1, 1);
    s.curve(guide)->construction = true;
    Pattern spec;
    spec.seeds = {circle};
    spec.along = guide;
    spec.spacing = 10.0;
    spec.count = 3;
    spec.angle2 = kPi / 2;
    spec.spacing2 = 6.0;
    spec.count2 = 2;
    const Id id = s.addPattern(spec);
    ASSERT_NE(id, 0);
    ASSERT_EQ(s.pattern(id)->copies.size(), 5u);
    ASSERT_TRUE(solve(s).converged);
    const double h = std::sqrt(0.5);
    expectNear(at(s, s.curve(instance(*s.pattern(id), 2, 1).items[0])->center), {20 * h, 20 * h + 6});

    // The copies follow the line round, and the seed's radius.
    s.point(s.curve(guide)->p2)->x = 0.0;
    s.addRelation(ConstraintType::Vertical, {guide});
    s.constraint(radius)->value = 3.0;
    ASSERT_TRUE(solve(s).converged);
    const Curve& far = *s.curve(instance(*s.pattern(id), 2, 1).items[0]);
    expectNear(at(s, far.center), {0, 26});
    EXPECT_NEAR(far.radius, 3.0, 1e-6);

    // No second direction to go along, or nothing that can be copied: no pattern.
    Pattern bad = spec;
    bad.along = s.curve(guide)->p1;
    EXPECT_EQ(s.addPattern(bad), 0);
    bad = spec;
    bad.seeds = {s.origin()};
    EXPECT_EQ(s.addPattern(bad), 0);
    bad = spec;
    bad.count = 1;
    bad.count2 = 1;
    EXPECT_EQ(s.addPattern(bad), 0);
}

TEST(SketchPatterns, RoundACentreWithEveryShape) {
    Sketch s;
    std::vector<Id> seeds;
    seeds.push_back(s.addArc(10, 0, 12, 0, 10, 2));
    const P2 from{24, 1}, to{18, 4};
    seeds.push_back(s.addEllipse({20, 0}, {24, 0}, 2.0, &from, &to));
    seeds.push_back(s.addSpline({{30, 0}, {32, 2}, {34, 0}, {36, 3}}, true));
    s.addHandle(seeds.back(), false);
    seeds.push_back(s.addConic({40, 0}, {42, 3}, {44, 0}, 0.4));
    seeds.push_back(s.addPoint(50, 1));
    seeds.push_back(s.addCircle(60, 0, 1.5));
    for (Id seed : seeds) {
        ASSERT_NE(seed, 0);
    }
    const int alone = solve(s).dof;

    Pattern spec;
    spec.kind = PatternKind::Circular;
    spec.seeds = seeds;
    spec.center = s.origin();
    spec.count = 6;
    const Id id = s.addPattern(spec);
    ASSERT_NE(id, 0);
    EXPECT_EQ(s.name(id), "CircularPattern1");
    const SolveResult r = solve(s);
    EXPECT_TRUE(r.converged);
    EXPECT_EQ(r.dof, alone); // the copies bring no freedom of their own
    EXPECT_NE(r.status, SketchStatus::OverDefined);
    EXPECT_TRUE(r.redundant.empty());

    const PatternCopy& third = instance(*s.pattern(id), 2);
    const double turn = 2 * kPi / 3;
    expectNear(at(s, s.curve(third.items[0])->p2), turned({10, 2}, turn));
    expectNear(at(s, s.curve(third.items[1])->points[0]), turned({24, 0}, turn));
    expectNear(at(s, s.curve(third.items[1])->p2), turned(at(s, s.curve(seeds[1])->p2), turn));
    expectNear(at(s, s.curve(third.items[2])->startHandle), turned(at(s, s.curve(seeds[2])->startHandle), turn));
    expectNear(at(s, third.items[4]), turned({50, 1}, turn));

    // Moving the seeds moves the copies, the arc's and the ellipse's ends included.
    SolveOptions drag;
    drag.dragPoint = s.curve(seeds[0])->p2;
    drag.dragX = 10.0;
    drag.dragY = -2.0;
    ASSERT_TRUE(solve(s, drag).converged);
    expectNear(at(s, s.curve(third.items[0])->p2), turned(at(s, s.curve(seeds[0])->p2), turn));
    s.addDimension(ConstraintType::Radius, {seeds[5]}, 2.5);
    ASSERT_TRUE(solve(s).converged);
    EXPECT_NEAR(s.curve(instance(*s.pattern(id), 5).items[5])->radius, 2.5, 1e-6);

    // Part of a turn: the ends of the sweep are the first and last places.
    s.pattern(id)->sweep = -kPi;
    s.pattern(id)->count = 3;
    ASSERT_TRUE(solve(s).converged);
    EXPECT_EQ(s.pattern(id)->copies.size(), 2u);
    expectNear(at(s, instance(*s.pattern(id), 2).items[4]), {-50, -1});
    expectNear(at(s, instance(*s.pattern(id), 1).items[4]), {1, -50});
}

TEST(SketchPatterns, RemovingAndSkipping) {
    Sketch s;
    const Id seed = s.addLine(0, 0, 0, 5);
    const Id guide = s.addLine(0, -2, 10, -2);
    Pattern spec;
    spec.seeds = {seed};
    spec.along = guide;
    spec.spacing = 3.0;
    spec.count = 4;
    const Id id = s.addPattern(spec);
    ASSERT_EQ(s.pattern(id)->copies.size(), 3u);
    const size_t curves = s.curves().size();

    // A copy, or one of its points, takes its instance, which stays skipped.
    ASSERT_TRUE(s.remove(instance(*s.pattern(id), 1).items[0]));
    ASSERT_TRUE(s.remove(s.curve(instance(*s.pattern(id), 3).items[0])->p2));
    EXPECT_EQ(s.pattern(id)->copies.size(), 1u);
    EXPECT_EQ(s.curves().size(), curves - 2);
    ASSERT_TRUE(solve(s).converged);
    EXPECT_EQ(s.pattern(id)->copies.size(), 1u);
    s.pattern(id)->skip.erase(s.pattern(id)->skip.begin());
    ASSERT_TRUE(solve(s).converged);
    EXPECT_EQ(s.pattern(id)->copies.size(), 2u);
    expectNear(at(s, s.curve(instance(*s.pattern(id), 1).items[0])->p2), {3, 5});

    // A copy is its seed's shape: it is not trimmed, extended or rounded on its own.
    const Id kept = instance(*s.pattern(id), 1).items[0];
    EXPECT_FALSE(trim(s, kept, at(s, s.curve(kept)->p2)));
    EXPECT_FALSE(extend(s, kept, at(s, s.curve(kept)->p2)));
    EXPECT_FALSE(filletCorner(s, s.curve(kept)->p1, 0.5, false));

    // Its line gone, the pattern keeps going the same way.
    ASSERT_TRUE(s.remove(guide));
    EXPECT_EQ(s.pattern(id)->along, 0);
    EXPECT_NEAR(s.pattern(id)->angle, 0.0, 1e-12);
    ASSERT_TRUE(solve(s).converged);
    expectNear(at(s, s.curve(instance(*s.pattern(id), 2).items[0])->p1), {6, 0});

    // The pattern itself takes its copies and leaves the seed; the seed takes the pattern.
    spec.along = 0;
    const Id again = s.addPattern(spec);
    ASSERT_NE(again, 0);
    ASSERT_TRUE(s.remove(again));
    EXPECT_FALSE(s.pattern(again));
    EXPECT_TRUE(s.curve(seed));
    ASSERT_TRUE(s.remove(seed));
    EXPECT_FALSE(s.pattern(id));
    EXPECT_EQ(s.curves().size(), 0u);

    // A circular pattern whose centre goes gets a point of its own there.
    const Id hub = s.addCircle(5, 5, 1);
    const Id spoke = s.addLine(7, 5, 9, 5);
    Pattern round;
    round.kind = PatternKind::Circular;
    round.seeds = {spoke};
    round.center = s.curve(hub)->center;
    round.count = 4;
    const Id wheel = s.addPattern(round);
    ASSERT_NE(wheel, 0);
    ASSERT_TRUE(s.remove(hub));
    const Point* centre = s.point(s.pattern(wheel)->center);
    ASSERT_TRUE(centre);
    EXPECT_EQ(centre->owner, 0);
    expectNear({centre->x, centre->y}, {5, 5});
    ASSERT_TRUE(solve(s).converged);
    expectNear(at(s, s.curve(instance(*s.pattern(wheel), 1).items[0])->p2), {5, 9});
}

TEST(SketchPatterns, CountsKeepTheCopiesThatStay) {
    Sketch s;
    const Id seed = s.addLine(0, 0, 2, 3);
    const Id other = s.addLine(20, 20, 25, 20);
    s.addRelation(ConstraintType::Fix, {other});
    Pattern spec;
    spec.seeds = {seed};
    spec.spacing = 5.0;
    spec.count = 3;
    const Id id = s.addPattern(spec);
    const Id copy = instance(*s.pattern(id), 1).items[0];
    const Id parallel = s.addRelation(ConstraintType::Parallel, {copy, other});
    ASSERT_NE(parallel, 0);
    ASSERT_TRUE(solve(s).converged);
    // The seed turned with its copy.
    const Curve& k = *s.curve(seed);
    EXPECT_NEAR(at(s, k.p2).y - at(s, k.p1).y, 0.0, 1e-6);

    s.pattern(id)->count = 5;
    ASSERT_TRUE(solve(s).converged);
    EXPECT_EQ(s.pattern(id)->copies.size(), 4u);
    EXPECT_EQ(instance(*s.pattern(id), 1).items[0], copy);
    s.pattern(id)->count = 2;
    ASSERT_TRUE(solve(s).converged);
    EXPECT_EQ(s.pattern(id)->copies.size(), 1u);
    EXPECT_TRUE(s.constraint(parallel));

    // A seed that changes shape gets new copies of the new shape.
    const Id wave = s.addSpline({{0, 10}, {2, 12}, {4, 10}, {6, 12}}, false, 3);
    Pattern waves;
    waves.seeds = {wave};
    waves.angle = kPi / 2;
    waves.spacing = 4.0;
    waves.count = 3;
    const Id w = s.addPattern(waves);
    ASSERT_TRUE(s.remove(s.curve(wave)->points[1]));
    ASSERT_TRUE(solve(s).converged);
    const Curve& copied = *s.curve(instance(*s.pattern(w), 2).items[0]);
    EXPECT_EQ(copied.points.size(), 3u);
    expectNear(at(s, copied.points[1]), {4, 18});
}

TEST(SketchPatterns, File) {
    Sketch s;
    const Rectangle r = rectangle(s);
    Pattern spec;
    spec.seeds = r.lines;
    spec.count = 3;
    spec.count2 = 2;
    spec.skip = {{1, 1}};
    const Id id = s.addPattern(spec);
    ASSERT_EQ(s.pattern(id)->copies.size(), 4u);
    Pattern round;
    round.kind = PatternKind::Circular;
    round.seeds = {s.addPoint(3, 3)};
    round.center = s.origin();
    round.count = 5;
    round.sweep = kPi;
    ASSERT_NE(s.addPattern(round), 0);
    ASSERT_TRUE(solve(s).converged);

    Sketch back;
    std::string error;
    ASSERT_TRUE(Sketch::fromJson(s.toJson(), back, &error)) << error;
    EXPECT_EQ(back, s);

    // A copy that is not there, or another's, does not load.
    auto broken = s.toJson();
    broken["patterns"][0]["copies"][0]["items"][0] = 9999;
    EXPECT_FALSE(Sketch::fromJson(broken, back, &error));
    broken = s.toJson();
    broken["patterns"][0]["copies"][1]["items"] = broken["patterns"][0]["copies"][0]["items"];
    EXPECT_FALSE(Sketch::fromJson(broken, back, &error));
    broken = s.toJson();
    broken["patterns"][1]["center"] = 0;
    EXPECT_FALSE(Sketch::fromJson(broken, back, &error));
}

TEST(SketchPatterns, BigPatternsSolveTheSameWay) {
    // 143 copies all read the seed: the solver takes its sparse way round, with the same results.
    Sketch s;
    const Id seed = s.addCircle(0, 0, 2);
    Pattern spec;
    spec.seeds = {seed};
    spec.count = spec.count2 = 12;
    spec.spacing = spec.spacing2 = 10.0;
    const Id id = s.addPattern(spec);
    ASSERT_TRUE(solve(s).converged);
    SolveOptions drag;
    drag.dragPoint = s.curve(seed)->center;
    drag.dragX = 3.0;
    drag.dragY = 4.0;
    drag.analyse = false;
    ASSERT_TRUE(solve(s, drag).converged);
    expectNear(at(s, s.curve(seed)->center), {3, 4}, 1e-5);
    expectNear(at(s, s.curve(instance(*s.pattern(id), 11, 11).items[0])->center), {113, 114}, 1e-5);
    EXPECT_NEAR(s.curve(seed)->radius, 2.0, 1e-9); // nothing asked the radius to change

    s.addDimension(ConstraintType::Radius, {seed}, 1.5);
    s.addRelation(ConstraintType::Coincident, {s.origin(), s.curve(seed)->center});
    const SolveResult r = solve(s);
    ASSERT_TRUE(r.converged);
    EXPECT_EQ(r.status, SketchStatus::FullyDefined);
    EXPECT_NEAR(s.curve(instance(*s.pattern(id), 7, 3).items[0])->radius, 1.5, 1e-9);
    expectNear(at(s, s.curve(instance(*s.pattern(id), 7, 3).items[0])->center), {70, 30});
}
