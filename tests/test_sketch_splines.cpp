// Sketch splines (PLAN.md 12.1): the curve math, the solver's spline relations, regions and
// profiles bounded by splines, and the editing operations on them.

#include "SketchFixtures.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "sketch/Spline.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>

using namespace bl;
using namespace bl::sketch;
using namespace bl::sketch::test;

namespace {

constexpr double kPi = std::numbers::pi;
const gp_Ax3 kFront(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));

void expectNear(P2 p, P2 q, double tol = kTol) {
    EXPECT_NEAR(p.x, q.x, tol);
    EXPECT_NEAR(p.y, q.y, tol);
}

// Largest distance from points along `piece` to the curve `whole`.
double strayFrom(const BSpline& piece, const BSpline& whole) {
    std::vector<P2> pts;
    piece.sample(16, pts);
    double worst = 0.0;
    for (const P2& p : pts) {
        worst = std::max(worst, length(whole.at(whole.closest(p)) - p));
    }
    return worst;
}

// The arch y = 30 t (1 - t), x = 30 t^2 - 20 t^3 from (0,0) to (10,0): a cubic with control points
// (0,0), (0,10), (10,10), (10,0). With the chord it bounds an area of 60.
Id addArch(Sketch& s) { return s.addSpline({{0, 0}, {0, 10}, {10, 10}, {10, 0}}, false, 3); }

} // namespace

TEST(SketchSplines, ControlSplineIsTheBezierCurve) {
    Sketch s;
    const Curve& c = *s.curve(addArch(s));
    const auto b = splineOf(s, c);
    EXPECT_EQ(b->degree, 3);
    EXPECT_DOUBLE_EQ(b->first(), 0.0);
    EXPECT_DOUBLE_EQ(b->last(), 1.0);
    expectNear(b->at(0.0), {0, 0});
    expectNear(b->at(1.0), {10, 0});
    expectNear(b->at(0.5), {5, 7.5});
    expectNear(b->derivative(0.0), {0, 30}); // 3 (P1 - P0)
    expectNear(b->derivative(1.0, 2), {-60, -60}); // 6 (P1 - 2 P2 + P3)
    EXPECT_NEAR(b->closest({5, 20}), 0.5, 1e-9);
    EXPECT_EQ(c.p1, c.points.front());
    EXPECT_EQ(c.p2, c.points.back());
    EXPECT_EQ(s.name(c.id), "Spline1");
}

TEST(SketchSplines, ClosestWhereTheEndsMeet) {
    // An open loop: its first and last samples are one point, and the nearer of the two in index
    // order can be the end on the wrong side.
    BSpline b;
    b.degree = 3;
    b.poles = {{0, 0}, {-4, 6}, {6, 10}, {10, 4}, {6, -4}, {0, 0}};
    b.knots = {0, 0, 0, 0, 1, 2, 3, 3, 3, 3};
    for (const double t : {0.02, 0.1, 0.3, 2.7, 2.9, 2.98, 1.5}) {
        const P2 p = b.at(t);
        EXPECT_LT(length(b.at(b.closest(p)) - p), 1e-9) << "at " << t;
        EXPECT_NEAR(b.closest(p), t, 1e-7) << "at " << t;
    }
}

TEST(SketchSplines, FitSplinesPassThroughTheirPoints) {
    const std::vector<P2> pts{{0, 0}, {5, 3}, {9, 1}, {14, 6}, {20, 2}, {24, 8}};
    for (const bool closed : {false, true}) {
        for (const int degree : {3, 5}) {
            Sketch s;
            const Id id = s.addSpline(pts, true, degree, closed);
            ASSERT_NE(id, 0);
            const auto b = splineOf(s, *s.curve(id));
            EXPECT_EQ(b->degree, degree);
            EXPECT_EQ(b->closed, closed);
            for (const P2& p : pts) {
                EXPECT_LT(length(b->at(b->closest(p)) - p), 1e-9) << "degree " << degree << (closed ? " closed" : " open");
            }
            if (closed) {
                expectNear(b->at(b->first()), b->at(b->last()));
                expectNear(b->derivative(b->first()), b->derivative(b->last()), 1e-6);
                expectNear(b->derivative(b->first(), 2), b->derivative(b->last(), 2), 1e-6);
            } else {
                expectNear(b->at(b->first()), pts.front());
                expectNear(b->at(b->last()), pts.back());
            }
        }
    }
    Sketch s;
    EXPECT_EQ(s.addSpline({{0, 0}}, true), 0);
    EXPECT_EQ(s.addSpline({{0, 0}, {1, 1}}, true, 3, true), 0);
}

TEST(SketchSplines, HandlesSetTheEndDirections) {
    Sketch s;
    const Id id = s.addSpline({{0, 0}, {10, 5}, {20, 0}}, true);
    const Id h1 = s.addHandle(id, false);
    const Id h2 = s.addHandle(id, true);
    ASSERT_NE(h1, 0);
    ASSERT_NE(h2, 0);
    EXPECT_EQ(s.addHandle(id, false), h1);
    s.point(h1)->x = 0;
    s.point(h1)->y = 6; // straight up out of the start
    s.point(h2)->x = 26;
    s.point(h2)->y = 0; // arriving heading left... from the right
    const auto b = splineOf(s, *s.curve(id));
    EXPECT_NEAR(cross(normalized(b->derivative(b->first())), P2{0, 1}), 0.0, 1e-12);
    EXPECT_GT(b->derivative(b->first()).y, 0.0);
    EXPECT_NEAR(cross(normalized(b->derivative(b->last())), P2{1, 0}), 0.0, 1e-12);
    EXPECT_LT(b->derivative(b->last()).x, 0.0);
    for (const P2& p : {P2{0, 0}, P2{10, 5}, P2{20, 0}}) {
        EXPECT_LT(length(b->at(b->closest(p)) - p), 1e-9);
    }
    // Deleting a handle frees that end again; the curve stays.
    EXPECT_TRUE(s.remove(h1));
    ASSERT_NE(s.curve(id), nullptr);
    EXPECT_EQ(s.curve(id)->startHandle, 0);
    EXPECT_EQ(s.point(h1), nullptr);
    // A control spline, a closed one, or a line has no handles.
    EXPECT_EQ(s.addHandle(addArch(s), false), 0);
    EXPECT_EQ(s.addHandle(s.addSpline({{0, 0}, {5, 5}, {10, 0}}, true, 3, true), false), 0);
    EXPECT_EQ(s.addHandle(s.addLine(0, 0, 1, 1), false), 0);
}

TEST(SketchSplines, RemovingPoints) {
    Sketch s;
    const Id id = s.addSpline({{0, 0}, {5, 3}, {10, 0}, {15, 3}}, true);
    const std::vector<Id> pts = s.curve(id)->points;
    ASSERT_TRUE(s.remove(pts[1])); // an inner point goes, the spline stays
    ASSERT_NE(s.curve(id), nullptr);
    EXPECT_EQ(s.curve(id)->points.size(), 3u);
    ASSERT_TRUE(s.remove(pts[3])); // the end: the next one becomes the end
    EXPECT_EQ(s.curve(id)->p2, pts[2]);
    ASSERT_TRUE(s.remove(pts[2])); // down to two: the spline goes with it
    EXPECT_EQ(s.curve(id), nullptr);
    EXPECT_EQ(s.point(pts[0]), nullptr);
}

TEST(SketchSplines, SegmentsLieOnTheCurve) {
    Sketch s;
    const Id open = s.addSpline({{0, 0}, {5, 3}, {9, 1}, {14, 6}, {20, 2}}, true);
    const Id closed = s.addSpline({{0, 0}, {10, -2}, {14, 6}, {6, 12}, {-3, 7}}, false, 3, true);
    for (const Id id : {open, closed}) {
        const BSpline b = *splineOf(s, *s.curve(id));
        const double end = b.last();
        for (const auto& [a, z] : std::vector<std::pair<double, double>>{{0.0, end}, {0.3, 2.7}, {1.0, 2.0}, {0.2, 0.25}}) {
            const BSpline part = segment(b, a, z);
            EXPECT_LT(strayFrom(part, b), 1e-9);
            expectNear(part.at(part.first()), b.at(a));
            expectNear(part.at(part.last()), b.at(z));
            EXPECT_NEAR(part.last() - part.first(), z - a, 1e-12);
        }
    }
    // Round past the end of a closed curve.
    const BSpline b = *splineOf(s, *s.curve(closed));
    const BSpline part = segment(b, b.last() - 1.5, b.last() + 1.0);
    EXPECT_LT(strayFrom(part, b), 1e-9);
    expectNear(part.at(part.last()), b.at(1.0));
}

TEST(SketchSplines, SolverHoldsSplineRelations) {
    Sketch s;
    const Id line = s.addLine(-10, 0, 0, 0);
    const Id spline = s.addSpline({{0.2, 0.1}, {3, 4}, {6, 0}, {9, 2}}, false);
    const Curve sp = *s.curve(spline);
    s.addRelation(ConstraintType::Coincident, {s.curve(line)->p2, sp.p1});
    ASSERT_NE(s.addRelation(ConstraintType::Tangent, {spline, line}), 0);
    const Id p = s.addPoint(6, 3);
    s.addRelation(ConstraintType::PointOnCurve, {p, spline});
    const SolveResult r = solve(s);
    ASSERT_TRUE(r.converged);
    const auto b = splineOf(s, *s.curve(spline));
    expectNear(pointOf(s, sp.p1), pointOf(s, s.curve(line)->p2));
    EXPECT_NEAR(cross(normalized(b->derivative(0.0)), normalized(pointOf(s, s.curve(line)->p2) - pointOf(s, s.curve(line)->p1))), 0.0, 1e-8);
    EXPECT_LT(distanceToCurve(s, *s.curve(spline), pointOf(s, p)), 1e-8);
    // 4 (line) + 8 (spline) + 2 (point) - 2 coincident - 1 tangent - 1 on curve.
    EXPECT_EQ(r.dof, 10);

    // A fit spline tangent to an arc gets a handle at that end.
    Sketch t;
    const Id arc = t.addArc(0, 0, 10, 0, 0, 10);
    const Id fit = t.addSpline({{0, 10}, {-6, 14}, {-12, 9}}, true);
    t.addRelation(ConstraintType::Coincident, {t.curve(arc)->p2, t.curve(fit)->p1});
    ASSERT_NE(t.addRelation(ConstraintType::Tangent, {arc, fit}), 0);
    EXPECT_NE(t.curve(fit)->startHandle, 0);
    EXPECT_EQ(t.curve(fit)->endHandle, 0);
    ASSERT_TRUE(solve(t).converged);
    const auto f = splineOf(t, *t.curve(fit));
    const P2 radial = normalized(pointOf(t, t.curve(fit)->p1) - centerOf(t, *t.curve(arc)));
    EXPECT_NEAR(dot(normalized(f->derivative(f->first())), radial), 0.0, 1e-8);

    // Fixed: every point of it, handles included.
    const SolveResult before = solve(t);
    t.addRelation(ConstraintType::Fix, {fit});
    const SolveResult after = solve(t);
    ASSERT_TRUE(after.converged);
    EXPECT_TRUE(after.isDefined(fit));
    EXPECT_EQ(before.dof - after.dof, 2 * static_cast<int>(pointsOf(*t.curve(fit)).size()));
}

TEST(SketchSplines, FileRoundTrip) {
    Sketch s;
    const Id fit = s.addSpline({{0, 0}, {5, 3}, {10, 0}}, true, 5);
    s.addHandle(fit, true);
    const Id loop = s.addSpline({{0, 0}, {10, -2}, {14, 6}, {6, 12}}, false, 3, true);
    const Id knotted = s.addSpline({{0, 0}, {1, 2}, {3, 2}, {4, 0}, {6, 1}}, false, 3);
    s.curve(knotted)->knots = {0, 0, 0, 0, 0.3, 1, 1, 1, 1};
    s.addRelation(ConstraintType::Fix, {loop});
    Sketch back;
    std::string error;
    ASSERT_TRUE(Sketch::fromJson(nlohmann::json::parse(s.toJson().dump()), back, &error)) << error;
    EXPECT_EQ(back, s);
    expectNear(splineOf(back, *back.curve(knotted))->at(0.5), splineOf(s, *s.curve(knotted))->at(0.5));

    // Damaged: a missing point, or ends that are not the first and last points.
    nlohmann::json j = s.toJson();
    for (auto& c : j["curves"]) {
        if (c["id"] == fit) {
            c["p2"] = c["points"][0];
        }
    }
    EXPECT_FALSE(Sketch::fromJson(j, back, &error));
    j = s.toJson();
    for (auto& c : j["curves"]) {
        if (c["id"] == loop) {
            c["points"].push_back(9999);
        }
    }
    EXPECT_FALSE(Sketch::fromJson(j, back, &error));
}

TEST(SketchSplines, RegionsAndProfiles) {
    // The arch closed by its chord: area 60.
    Sketch s;
    const Id arch = addArch(s);
    const Id chord = s.addLine(10, 0, 0, 0);
    s.addRelation(ConstraintType::Coincident, {s.curve(arch)->p2, s.curve(chord)->p1});
    s.addRelation(ConstraintType::Coincident, {s.curve(chord)->p2, s.curve(arch)->p1});
    const Contours contours = findRegions(s);
    ASSERT_EQ(contours.regions.size(), 1u);
    EXPECT_NEAR(std::abs(contours.regions[0].area), 60.0, 0.1); // a polygon through the curve
    std::string error;
    const kernel::Profile profile = kernel::buildProfile(s, kFront, contours, kernel::defaultRegions(contours), &error);
    ASSERT_EQ(profile.faces.size(), 1u) << error;
    const kernel::NamedShape solid = kernel::extrude(profile, gp::DZ(), 2.0, "E", "S", &error);
    ASSERT_FALSE(solid.isNull()) << error;
    const kernel::ShapeStats stats = kernel::computeStats(solid.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.volume, 120.0, 1e-6);
    EXPECT_EQ(solid.find("E/Side(S:" + std::to_string(arch) + ")").size(), 1u);

    // A spline across a rectangle splits it in two; together they are the whole rectangle.
    Sketch r;
    addRectangle(r, {0, 0}, {10, 5});
    r.addSpline({{-2, 2}, {3, 4}, {7, 1}, {12, 3}}, true);
    const Contours split = findRegions(r);
    ASSERT_EQ(split.regions.size(), 2u);
    EXPECT_NEAR(std::abs(split.regions[0].area) + std::abs(split.regions[1].area), 50.0, 1e-6);
    const kernel::Profile both = kernel::buildProfile(r, kFront, split, {0, 1}, &error);
    ASSERT_EQ(both.faces.size(), 1u) << error; // neighbours are joined: they extrude to one body
    const kernel::NamedShape slab = kernel::extrude(both, gp::DZ(), 1.0, "E", "S", &error);
    ASSERT_FALSE(slab.isNull()) << error;
    EXPECT_TRUE(kernel::computeStats(slab.shape).valid);
    EXPECT_NEAR(kernel::computeStats(slab.shape).volume, 50.0, 1e-6);

    // A closed spline on its own, with a hole cut by a circle: near the circle's area for points
    // on a circle.
    Sketch c;
    std::vector<P2> ring;
    for (int i = 0; i < 8; ++i) {
        ring.push_back({10.0 * std::cos(i * kPi / 4), 10.0 * std::sin(i * kPi / 4)});
    }
    c.addSpline(ring, true, 3, true);
    c.addCircle(0, 0, 3);
    const Contours disc = findRegions(c);
    const kernel::Profile washer = kernel::buildProfile(c, kFront, disc, kernel::defaultRegions(disc), &error);
    ASSERT_EQ(washer.faces.size(), 1u) << error;
    const kernel::NamedShape w = kernel::extrude(washer, gp::DZ(), 1.0, "E", "S", &error);
    ASSERT_FALSE(w.isNull()) << error;
    EXPECT_TRUE(kernel::computeStats(w.shape).valid);
    EXPECT_NEAR(kernel::computeStats(w.shape).volume, 100.0 * kPi - 9.0 * kPi, 0.01 * 100.0 * kPi);
}

TEST(SketchSplines, TrimKeepsTheCurve) {
    Sketch s;
    const Id arch = addArch(s);
    const BSpline before = *splineOf(s, *s.curve(arch));
    const Id cut = s.addLine(5, -1, 5, 12);
    // Trim off the right half: the left half stays, ending on the line.
    ASSERT_TRUE(trim(s, arch, {9.5, 2}));
    const Curve& left = *s.curve(arch);
    EXPECT_FALSE(left.fit);
    expectNear(pointOf(s, left.p2), {5, 7.5});
    expectNear(pointOf(s, left.p1), {0, 0});
    EXPECT_LT(strayFrom(*splineOf(s, left), before), 1e-9);
    EXPECT_TRUE(std::any_of(s.constraints().begin(), s.constraints().end(), [&](const Constraint& c) {
        return c.type == ConstraintType::PointOnCurve && c.refs == std::vector<Id>{left.p2, cut};
    }));

    // Cut out a middle part of a fit spline between two lines: two exact pieces.
    Sketch m;
    const Id fit = m.addSpline({{0, 0}, {5, 3}, {10, 0}, {15, 3}, {20, 0}}, true);
    const BSpline whole = *splineOf(m, *m.curve(fit));
    const Id startFix = m.addRelation(ConstraintType::Fix, {m.curve(fit)->p1});
    m.addLine(6, -5, 6, 5);
    m.addLine(14, -5, 14, 5);
    ASSERT_TRUE(trim(m, fit, {10, 0}));
    std::vector<const Curve*> pieces;
    for (const Curve& c : m.curves()) {
        if (c.type == CurveType::Spline) {
            pieces.push_back(&c);
        }
    }
    ASSERT_EQ(pieces.size(), 2u);
    for (const Curve* c : pieces) {
        EXPECT_LT(strayFrom(*splineOf(m, *c), whole), 1e-9);
    }
    EXPECT_NEAR(pointOf(m, pieces[0]->p2).x, 6.0, 1e-9);
    EXPECT_NEAR(pointOf(m, pieces[1]->p1).x, 14.0, 1e-9);
    ASSERT_NE(m.constraint(startFix), nullptr); // the kept end kept its relation
    EXPECT_EQ(m.constraint(startFix)->refs[0], pieces[0]->p1);
    EXPECT_TRUE(solve(m).converged);

    // A closed spline needs two cuts; it becomes the open part away from the pick.
    Sketch c;
    std::vector<P2> ring;
    for (int i = 0; i < 6; ++i) {
        ring.push_back({10.0 * std::cos(i * kPi / 3), 10.0 * std::sin(i * kPi / 3)});
    }
    const Id loop = c.addSpline(ring, true, 3, true);
    const BSpline circle = *splineOf(c, *c.curve(loop));
    c.addLine(0, -20, 0, 20);
    ASSERT_TRUE(trim(c, loop, {10, 0}));
    const Curve& half = *c.curve(loop);
    EXPECT_FALSE(half.closed);
    EXPECT_TRUE(hasEnds(half));
    EXPECT_LT(pointOf(c, half.p1).x, 1e-6);
    EXPECT_LT(strayFrom(*splineOf(c, half), circle), 1e-9);
    EXPECT_LT(midpointOf(c, half).x, 0.0); // the left half is kept
}

TEST(SketchSplines, MirrorOffsetAndDoctor) {
    Sketch s;
    const Id axis = s.addLine(0, -10, 0, 10);
    const Id fit = s.addSpline({{1, 0}, {4, 3}, {8, 1}}, true);
    s.addHandle(fit, false);
    const std::vector<Id> copies = mirror(s, {fit}, axis);
    ASSERT_EQ(copies.size(), 1u);
    const Curve& image = *s.curve(copies[0]);
    ASSERT_EQ(image.type, CurveType::Spline);
    ASSERT_NE(image.startHandle, 0);
    const auto a = splineOf(s, *s.curve(fit)), b = splineOf(s, image);
    for (double t : {0.0, 0.7, 1.3, 2.0}) {
        const P2 p = a->at(t * a->last() / 2.0);
        EXPECT_LT(length(b->at(b->closest({-p.x, p.y})) - P2{-p.x, p.y}), 1e-9);
    }
    EXPECT_TRUE(solve(s).converged);

    // Offset: a curve 1 mm away all along (the stand-in fit spline is that close).
    Sketch o;
    const Id src = o.addSpline({{0, 0}, {5, 3}, {10, 0}, {15, -2}}, true);
    const std::vector<Id> made = offset(o, {src}, 1.0);
    ASSERT_EQ(made.size(), 1u);
    const auto from = splineOf(o, *o.curve(src));
    std::vector<P2> pts;
    splineOf(o, *o.curve(made[0]))->sample(16, pts);
    for (const P2& p : pts) {
        EXPECT_NEAR(length(from->at(from->closest(p)) - p), 1.0, 2e-3);
    }

    // A chain of a line and a spline offsets into a joined chain.
    Sketch chain;
    const Id l = chain.addLine(-10, 0, 0, 0);
    const Id sp = chain.addSpline({{0, 0}, {3, 4}, {6, 0}, {9, 2}}, false);
    chain.addRelation(ConstraintType::Coincident, {chain.curve(l)->p2, chain.curve(sp)->p1});
    const std::vector<Id> both = offset(chain, {l, sp}, 0.5);
    ASSERT_EQ(both.size(), 2u);
    const Curve& nl = *chain.curve(both[0]);
    const Curve& ns = *chain.curve(both[1]);
    EXPECT_LT(std::min(length(pointOf(chain, nl.p2) - pointOf(chain, ns.p1)), length(pointOf(chain, nl.p1) - pointOf(chain, ns.p2))), 1e-6);

    // Doctor: the same spline twice.
    Sketch d;
    addArch(d);
    addArch(d);
    const std::vector<Issue> issues = diagnose(d, 0.1);
    EXPECT_TRUE(std::any_of(issues.begin(), issues.end(), [](const Issue& i) { return i.kind == IssueKind::Duplicate; }));
}
