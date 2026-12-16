// Relations added to a whole sketch at once, as for a drawing brought in without any, and the
// curvature-continuous (G2) relation (PLAN.md 12.1).

#include "SketchFixtures.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "sketch/Spline.h"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

using namespace bl::sketch;
using namespace bl::sketch::test;

namespace {

int count(const Sketch& s, const std::vector<Id>& ids, ConstraintType type) {
    return static_cast<int>(std::count_if(ids.begin(), ids.end(), [&](Id id) { return s.constraint(id)->type == type; }));
}

// Loose lines and arcs, as a drawing file gives them: a rectangle on the origin, a slot's end (two
// lines and the half circle joining them), two circles round one centre and a slanted line.
Sketch loose(double tilt = 0.0) {
    Sketch s;
    s.addLine(0, 0, 20, tilt);
    s.addLine(20, tilt, 20, 10);
    s.addLine(20, 10, 0, 10);
    s.addLine(0, 10, 0, 0);
    s.addLine(30, 0, 40, 0);
    s.addArc(40, 5, 40, 0, 40, 10);
    s.addLine(40, 10, 30, 10);
    s.addCircle(60, 5, 3);
    s.addCircle(60, 5, 5);
    s.addLine(70, 0, 75, 7);
    return s;
}

// Signed curvature of a curve leaving point `end` of it (its start or its end).
double bendLeaving(const Sketch& s, Id curve, bool atEnd) {
    const auto b = splineOf(s, *s.curve(curve));
    const double t = atEnd ? b->last() : b->first();
    const P2 d1 = b->derivative(t) * (atEnd ? -1.0 : 1.0), d2 = b->derivative(t, 2);
    return (d1.x * d2.y - d1.y * d2.x) / std::pow(std::hypot(d1.x, d1.y), 3.0);
}

} // namespace

TEST(SketchCurvature, ASplineBendsAsTheArcItLeaves) {
    // A quarter arc round (0, 0), radius 10, from (10, 0) to (0, 10); a control spline from near
    // its end, bending the other way.
    Sketch s;
    const Id arc = s.addArc(0, 0, 10, 0, 0, 10);
    const Id spline = s.addSpline({{0.5, 10.5}, {-5, 12}, {-10, 18}, {-12, 25}}, false, 3);
    ASSERT_NE(s.addRelation(ConstraintType::Curvature, {arc, spline}), 0);
    const SolveResult r = solve(s);
    ASSERT_TRUE(r.converged);
    EXPECT_TRUE(r.redundant.empty());
    const Curve& k = *s.curve(spline);
    const Curve& a = *s.curve(arc);
    EXPECT_NEAR(s.point(k.p1)->x, s.point(a.p2)->x, 1e-9);
    EXPECT_NEAR(s.point(k.p1)->y, s.point(a.p2)->y, 1e-9);
    const double radius = std::hypot(s.point(a.p2)->x - s.point(a.center)->x, s.point(a.p2)->y - s.point(a.center)->y);
    // Leaving the arc's end backwards turns clockwise; leaving into the spline, anticlockwise.
    EXPECT_NEAR(bendLeaving(s, spline, false), 1.0 / radius, 1e-7);
    const P2 heading = splineOf(s, k)->derivative(splineOf(s, k)->first());
    const P2 radial = pointOf(s, a.p2) - pointOf(s, a.center);
    EXPECT_NEAR(heading.x * radial.x + heading.y * radial.y, 0.0, 1e-7 * std::hypot(heading.x, heading.y) * radius);
}

TEST(SketchCurvature, TwoSplinesAndALine) {
    // A fit spline leaving a line straight (no bend where it starts), then a control spline
    // carrying on from its end with the same bend.
    Sketch s;
    const Id line = s.addLine(-10, 0, 0, 0);
    const Id fit = s.addSpline({{0, 0.2}, {6, 3}, {10, 8}}, true, 3);
    const Id next = s.addSpline({{10.3, 8.2}, {13, 13}, {18, 15}, {22, 15}}, false, 3);
    ASSERT_NE(s.addRelation(ConstraintType::Curvature, {line, fit}), 0);
    ASSERT_NE(s.addRelation(ConstraintType::Curvature, {fit, next}), 0);
    EXPECT_TRUE(s.curve(fit)->startHandle); // its start takes its direction from a handle now
    const SolveResult r = solve(s);
    ASSERT_TRUE(r.converged);
    EXPECT_TRUE(r.redundant.empty());
    EXPECT_NEAR(bendLeaving(s, fit, false), 0.0, 1e-7);
    EXPECT_NEAR(bendLeaving(s, fit, true) + bendLeaving(s, next, false), 0.0, 1e-7);
    EXPECT_GT(std::abs(bendLeaving(s, next, false)), 1e-3); // a real bend, not two straight ends

    // Two lines, or a curve with itself, cannot have it; neither can an arc and a line.
    EXPECT_EQ(s.addRelation(ConstraintType::Curvature, {line, line}), 0);
    const Id other = s.addLine(30, 0, 40, 0);
    EXPECT_EQ(s.addRelation(ConstraintType::Curvature, {line, other}), 0);
    const Id arc = s.addArc(50, 0, 55, 0, 50, 5);
    EXPECT_EQ(s.addRelation(ConstraintType::Curvature, {other, arc}), 0);

    // It is saved and read back.
    Sketch back;
    ASSERT_TRUE(Sketch::fromJson(s.toJson(), back));
    EXPECT_EQ(std::count_if(back.constraints().begin(), back.constraints().end(),
                            [](const Constraint& c) { return c.type == ConstraintType::Curvature; }),
              2);
}

TEST(SketchFoundRelations, WhatTheGeometryHas) {
    Sketch s = loose();
    const int before = solve(s).dof;
    const std::vector<Id> added = addFoundRelations(s);
    EXPECT_EQ(count(s, added, ConstraintType::Coincident), 7); // four corners, the origin, the slot's two joins
    EXPECT_EQ(count(s, added, ConstraintType::Horizontal), 4);
    EXPECT_EQ(count(s, added, ConstraintType::Vertical), 2);
    EXPECT_EQ(count(s, added, ConstraintType::Tangent), 2);
    EXPECT_EQ(count(s, added, ConstraintType::Concentric), 1);
    EXPECT_EQ(added.size(), 16u);
    const SolveResult r = solve(s);
    EXPECT_TRUE(r.converged);
    EXPECT_TRUE(r.redundant.empty());
    EXPECT_EQ(r.status, SketchStatus::UnderDefined);
    // The rectangle keeps its width and height; the slot end its lengths, radius and place; the
    // circles their centre and radii; the slanted line all four.
    EXPECT_EQ(r.dof, 2 + 5 + 4 + 4);
    EXPECT_LT(r.dof, before);

    // Again: nothing new.
    EXPECT_TRUE(addFoundRelations(s).empty());
}

TEST(SketchFoundRelations, WithinATolerance) {
    // A corner 4 microns off: not level as drawn, level within 0.01 mm.
    Sketch exact = loose(0.004);
    const std::vector<Id> strict = addFoundRelations(exact);
    EXPECT_EQ(count(exact, strict, ConstraintType::Horizontal), 3);

    Sketch near = loose(0.004);
    RelationSearch search;
    search.within = 0.01;
    search.concentric = false;
    const std::vector<Id> loose = addFoundRelations(near, search);
    EXPECT_EQ(count(near, loose, ConstraintType::Horizontal), 4);
    EXPECT_EQ(count(near, loose, ConstraintType::Concentric), 0);
    ASSERT_TRUE(solve(near).converged);
    const Curve& bottom = near.curves().front();
    EXPECT_NEAR(near.point(bottom.p2)->y, near.point(bottom.p1)->y, 1e-9);
}

TEST(SketchFoundRelations, CopiesAndLettersAreLeftAlone) {
    Sketch s;
    const Id a = s.addLine(0, 0, 5, 0);
    const Id b = s.addLine(5, 0, 5, 5);
    Pattern spec;
    spec.seeds = {a, b};
    spec.spacing = 10.0;
    spec.count = 3;
    ASSERT_NE(s.addPattern(spec), 0);
    const std::vector<Id> added = addFoundRelations(s);
    // The seed's join, its level and upright lines, and its start on the origin; nothing on copies.
    EXPECT_EQ(added.size(), 4u);
    for (Id c : added) {
        for (Id r : s.constraint(c)->refs) {
            EXPECT_FALSE(s.copyOf(r)) << s.name(r);
        }
    }
    const SolveResult r = solve(s);
    EXPECT_TRUE(r.converged);
    EXPECT_TRUE(r.redundant.empty());
}
