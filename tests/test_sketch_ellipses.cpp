// Sketch ellipses and conics (PLAN.md 12.1): the exact rational curves, the solver's equations for
// them, regions and solids bounded by them, and the editing operations on them.

#include "SketchFixtures.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "sketch/Spline.h"
#include "TimeLimits.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <functional>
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

// How far p is off the ellipse (centre c, half axis to a, minor half axis b), along the ray.
double offEllipse(P2 p, P2 c, P2 a, double b) {
    const double ra = length(a - c);
    const P2 u = (a - c) * (1.0 / ra), v{-u.y, u.x};
    const P2 d = p - c;
    return std::hypot(dot(d, u) / ra, dot(d, v) / b) - 1.0;
}

double strayFrom(const BSpline& piece, const BSpline& whole) {
    std::vector<P2> pts;
    piece.sample(16, pts);
    double worst = 0.0;
    for (const P2& p : pts) {
        worst = std::max(worst, length(whole.at(whole.closest(p)) - p));
    }
    return worst;
}

const Curve* firstOf(const Sketch& s, CurveType type) {
    for (const Curve& c : s.curves()) {
        if (c.type == type) {
            return &c;
        }
    }
    return nullptr;
}

} // namespace

TEST(SketchEllipses, TheCurveIsExact) {
    const P2 c{3, -2}, a{3 + 8 * std::cos(0.4), -2 + 8 * std::sin(0.4)};
    const BSpline e = makeEllipse(c, a, 5);
    EXPECT_TRUE(e.closed);
    expectNear(e.at(0.0), a, 1e-12);
    // A quarter on, counter-clockwise: the end of the minor half axis.
    expectNear(e.at(1.0), c + P2{-std::sin(0.4), std::cos(0.4)} * 5.0, 1e-12);
    for (int i = 0; i < 97; ++i) {
        const double t = 4.0 * i / 97.0;
        EXPECT_NEAR(offEllipse(e.at(t), c, a, 5), 0.0, 1e-12) << t;
        // The derivative is the curve's own direction.
        const P2 d = e.derivative(t), step = e.at(t + 1e-6) - e.at(t - 1e-6);
        EXPECT_NEAR(cross(normalized(d), normalized(step)), 0.0, 1e-6) << t;
    }

    // A partial ellipse, also one that runs over the major end.
    const P2 from = c + P2{-8, 0.5}, to = c + P2{6, -3};
    const BSpline part = makeEllipse(c, a, 5, &from, &to);
    EXPECT_FALSE(part.closed);
    EXPECT_LT(strayFrom(part, e), 1e-9);
    EXPECT_NEAR(offEllipse(part.at(part.first()), c, a, 5), 0.0, 1e-12);
    EXPECT_NEAR(cross(normalized(part.at(part.first()) - c), normalized(from - c)), 0.0, 1e-12);
    EXPECT_NEAR(cross(normalized(part.at(part.last()) - c), normalized(to - c)), 0.0, 1e-12);
    EXPECT_GT(cross(part.at(part.first()) - c, part.derivative(part.first())), 0.0); // counter-clockwise
}

TEST(SketchEllipses, ConicShoulderIsRho) {
    const P2 p0{0, 0}, apex{4, 9}, p2{10, 0};
    for (double rho : {0.2, 0.5, 0.8}) {
        const BSpline k = makeConic(p0, apex, p2, rho);
        expectNear(k.at(k.first()), p0, 1e-12);
        expectNear(k.at(k.last()), p2, 1e-12);
        const P2 mid = (p0 + p2) * 0.5;
        expectNear(k.at(0.5), mid + (apex - mid) * rho, 1e-12);
        EXPECT_NEAR(cross(normalized(k.derivative(k.first())), normalized(apex - p0)), 0.0, 1e-12);
        EXPECT_NEAR(cross(normalized(k.derivative(k.last())), normalized(p2 - apex)), 0.0, 1e-12);
    }
    Sketch s;
    EXPECT_EQ(s.addConic({0, 0}, {5, 0}, {10, 0}), 0); // an apex on the chord makes no conic
    const Id k = s.addConic(p0, apex, p2, 2.0);
    ASSERT_NE(k, 0);
    EXPECT_DOUBLE_EQ(s.curve(k)->rho, 0.99);
}

TEST(SketchEllipses, SolverKeepsTheShape) {
    Sketch s;
    const Id e = s.addEllipse({0, 0}, {6, 0}, 3);
    const P2 from{26, 1}, to{14, 1};
    const Id part = s.addEllipse({20, 0}, {26, 0}, 2, &from, &to);
    const Curve ce = *s.curve(e), cp = *s.curve(part);
    s.addRelation(ConstraintType::Fix, {ce.center});
    // Turn the ellipse: its major half axis now ends at (3, 4).
    const Id end = s.addPoint(3, 4);
    s.addRelation(ConstraintType::Fix, {end});
    s.addRelation(ConstraintType::Coincident, {ce.points[0], end});
    // Drag the partial ellipse's major end out.
    s.point(cp.points[0])->x = 28;
    s.point(cp.points[0])->y = 3;
    const SolveResult r = solve(s);
    ASSERT_TRUE(r.converged);
    const P2 c = pointOf(s, ce.center), a = pointOf(s, ce.points[0]), b = pointOf(s, ce.points[1]);
    expectNear(a, {3, 4});
    EXPECT_NEAR(dot(a - c, b - c), 0.0, 1e-9);
    const P2 pc = pointOf(s, cp.center), pa = pointOf(s, cp.points[0]), pb = pointOf(s, cp.points[1]);
    EXPECT_NEAR(dot(pa - pc, pb - pc), 0.0, 1e-9);
    for (Id q : {cp.p1, cp.p2}) {
        EXPECT_NEAR(offEllipse(pointOf(s, q), pc, pa, length(pb - pc)), 0.0, 1e-9);
    }
    // Full: 6 - 1 (right angle) - 2 (centre) - 2 (end) = 1, its minor half axis. Partial: 10 - 1 - 2.
    EXPECT_EQ(r.dof, 1 + 7);
}

TEST(SketchEllipses, FixedIsFullyDefined) {
    const P2 from{6, 1}, to{-6, 1};
    const std::vector<std::function<Id(Sketch&)>> makers = {
        [](Sketch& s) { return s.addEllipse({0, 0}, {6, 2}, 3); },
        [&](Sketch& s) { return s.addEllipse({20, 0}, {26, 0}, 2, &from, &to); },
        [](Sketch& s) { return s.addConic({0, 10}, {5, 20}, {10, 10}, 0.3); },
        [](Sketch& s) { return s.addArc(40, 0, 45, 0, 40, 5); },
    };
    for (size_t i = 0; i < makers.size(); ++i) {
        SCOPED_TRACE(i);
        Sketch s;
        const Id id = makers[i](s);
        ASSERT_NE(id, 0);
        s.addRelation(ConstraintType::Fix, {id});
        const SolveResult r = solve(s);
        ASSERT_TRUE(r.converged);
        EXPECT_EQ(r.dof, 0);
        EXPECT_TRUE(r.redundant.empty());
        EXPECT_EQ(r.status, SketchStatus::FullyDefined);
    }
}

TEST(SketchEllipses, SolverRelations) {
    // A line tangent to an ellipse, anywhere along it; a point on it; a conic's end tangent to a line.
    Sketch s;
    const Id e = s.addEllipse({0, 0}, {6, 0}, 3);
    const Curve ce = *s.curve(e);
    s.addRelation(ConstraintType::Fix, {e});
    const Id line = s.addLine(-10, 5, 10, 4);
    ASSERT_NE(s.addRelation(ConstraintType::Tangent, {line, e}), 0);
    const Id p = s.addPoint(2, -4);
    s.addRelation(ConstraintType::PointOnCurve, {p, e});
    ASSERT_TRUE(solve(s).converged);
    const P2 l0 = pointOf(s, s.curve(line)->p1), l1 = pointOf(s, s.curve(line)->p2);
    const P2 n = normalized(P2{-(l1 - l0).y, (l1 - l0).x});
    double lo = 1e300, hi = -1e300;
    for (int i = 0; i < 4000; ++i) {
        const double t = 2 * kPi * i / 4000.0;
        const double d = dot(P2{6 * std::cos(t), 3 * std::sin(t)} - l0, n);
        lo = std::min(lo, d);
        hi = std::max(hi, d);
    }
    EXPECT_NEAR(std::min(std::abs(lo), std::abs(hi)), 0.0, 1e-6); // touching
    EXPECT_TRUE(lo > -1e-6 || hi < 1e-6);                        // and not crossing
    EXPECT_NEAR(offEllipse(pointOf(s, p), {0, 0}, {6, 0}, 3), 0.0, 1e-9);

    Sketch t;
    const Id ln = t.addLine(-10, 0, 0, 0);
    const Id k = t.addConic({0.3, 0.2}, {5, 6}, {10, 0}, 0.4);
    t.addRelation(ConstraintType::Coincident, {t.curve(ln)->p2, t.curve(k)->p1});
    ASSERT_NE(t.addRelation(ConstraintType::Tangent, {k, ln}), 0);
    const Id q = t.addPoint(6, 4);
    t.addRelation(ConstraintType::PointOnCurve, {q, k});
    ASSERT_TRUE(solve(t).converged);
    const Curve ck = *t.curve(k);
    const P2 dir = pointOf(t, ck.points[0]) - pointOf(t, ck.p1);
    EXPECT_NEAR(cross(normalized(dir), normalized(pointOf(t, t.curve(ln)->p2) - pointOf(t, t.curve(ln)->p1))), 0.0, 1e-8);
    EXPECT_LT(distanceToCurve(t, ck, pointOf(t, q)), 1e-8);
}

TEST(SketchEllipses, RegionsAndSolids) {
    // An ellipse with a circle hole: the solid's volume is exact.
    Sketch s;
    s.addEllipse({0, 0}, {6 * std::cos(0.3), 6 * std::sin(0.3)}, 4);
    s.addCircle(1, 0, 1.5);
    const Contours contours = findRegions(s);
    std::string error;
    const kernel::Profile profile = kernel::buildProfile(s, kFront, contours, kernel::defaultRegions(contours), &error);
    ASSERT_EQ(profile.faces.size(), 1u) << error;
    const kernel::NamedShape solid = kernel::extrude(profile, gp::DZ(), 2.0, "E", "S", &error);
    ASSERT_FALSE(solid.isNull()) << error;
    const kernel::ShapeStats stats = kernel::computeStats(solid.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.volume, 2.0 * (kPi * 6 * 4 - kPi * 1.5 * 1.5), 1e-6);

    // A partial ellipse closed by its chord: the top half, area pi a b / 2.
    Sketch h;
    const P2 right{5, 0}, left{-5, 0};
    const Id half = h.addEllipse({0, 0}, {5, 0}, 3, &right, &left);
    const Id chord = h.addLine(-5, 0, 5, 0);
    h.addRelation(ConstraintType::Coincident, {h.curve(half)->p2, h.curve(chord)->p1});
    h.addRelation(ConstraintType::Coincident, {h.curve(chord)->p2, h.curve(half)->p1});
    const Contours top = findRegions(h);
    ASSERT_EQ(top.regions.size(), 1u);
    const kernel::Profile hp = kernel::buildProfile(h, kFront, top, kernel::defaultRegions(top), &error);
    ASSERT_EQ(hp.faces.size(), 1u) << error;
    const kernel::NamedShape slab = kernel::extrude(hp, gp::DZ(), 1.0, "E", "S", &error);
    ASSERT_FALSE(slab.isNull()) << error;
    EXPECT_NEAR(kernel::computeStats(slab.shape).volume, kPi * 5 * 3 / 2, 1e-6);

    // A parabola closed by its chord: two thirds of the triangle to its apex.
    Sketch p;
    const Id k = p.addConic({0, 0}, {5, 10}, {10, 0}, 0.5);
    const Id base = p.addLine(10, 0, 0, 0);
    p.addRelation(ConstraintType::Coincident, {p.curve(k)->p2, p.curve(base)->p1});
    p.addRelation(ConstraintType::Coincident, {p.curve(base)->p2, p.curve(k)->p1});
    const Contours under = findRegions(p);
    const kernel::Profile pp = kernel::buildProfile(p, kFront, under, kernel::defaultRegions(under), &error);
    ASSERT_EQ(pp.faces.size(), 1u) << error;
    const kernel::NamedShape arch = kernel::extrude(pp, gp::DZ(), 3.0, "E", "S", &error);
    ASSERT_FALSE(arch.isNull()) << error;
    EXPECT_NEAR(kernel::computeStats(arch.shape).volume, 3.0 * 100.0 / 3.0, 1e-6);
    EXPECT_EQ(arch.find("E/Side(S:" + std::to_string(k) + ")").size(), 1u);
}

// A half ellipse turned a full turn about its major axis: a spheroid, exact, in a fraction of a second.
// Measured about its middle, the moments of a body this symmetric come to nothing and the adaptive
// integration never settled (17 s for a turned conic).
TEST(SketchEllipses, TurnedSolidsMeasureQuickly) {
    Sketch h;
    const P2 right{40, 0}, left{-40, 0};
    const Id half = h.addEllipse({0, 0}, {40, 0}, 25, &right, &left);
    const Id chord = h.addLine(-40, 0, 40, 0);
    h.addRelation(ConstraintType::Coincident, {h.curve(half)->p2, h.curve(chord)->p1});
    h.addRelation(ConstraintType::Coincident, {h.curve(chord)->p2, h.curve(half)->p1});
    const Contours top = findRegions(h);
    std::string error;
    const kernel::Profile profile = kernel::buildProfile(h, kFront, top, kernel::defaultRegions(top), &error);
    ASSERT_EQ(profile.faces.size(), 1u) << error;
    const kernel::NamedShape spheroid =
        kernel::revolve(profile, gp_Ax1(gp::Origin(), gp::DX()), 2 * kPi, "R", "S", &error);
    ASSERT_FALSE(spheroid.isNull()) << error;
    const auto start = std::chrono::steady_clock::now();
    const double volume = kernel::shapeVolume(spheroid.shape);
    const kernel::MassProperties mass = kernel::massProperties(spheroid.shape, 1.0);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    EXPECT_NEAR(volume, 4.0 / 3.0 * kPi * 40 * 25 * 25, 1e-6 * volume);
    EXPECT_NEAR(mass.volume, volume, 1e-9 * volume);
    EXPECT_NEAR(mass.centre.Distance(gp::Origin()), 0.0, 1e-6);
    EXPECT_LT(seconds, bl::test::timeLimit(2.0));
    const std::array<double, 6> box = kernel::shapeBounds(spheroid.shape);
    EXPECT_NEAR(box[3] - box[0], 80, 1e-3);
    EXPECT_NEAR(box[4] - box[1], 50, 1e-3);
}

TEST(SketchEllipses, TrimKeepsTheCurve) {
    // A whole ellipse cut twice by a line keeps the part away from the pick.
    Sketch s;
    const Id e = s.addEllipse({0, 0}, {6, 0}, 3);
    const BSpline whole = *splineOf(s, *s.curve(e));
    const Id cut = s.addLine(2, -5, 2, 5);
    ASSERT_TRUE(trim(s, e, {6, 0}));
    const Curve& left = *s.curve(e);
    ASSERT_TRUE(hasEnds(left));
    EXPECT_NEAR(pointOf(s, left.p1).x, 2.0, 1e-9);
    EXPECT_NEAR(pointOf(s, left.p2).x, 2.0, 1e-9);
    EXPECT_GT(pointOf(s, left.p1).y, 0.0); // counter-clockwise from the top cut
    EXPECT_LT(strayFrom(*splineOf(s, left), whole), 1e-9);
    EXPECT_LT(splineOf(s, left)->at(0.5 * (splineOf(s, left)->first() + splineOf(s, left)->last())).x, -5.9);
    EXPECT_TRUE(std::any_of(s.constraints().begin(), s.constraints().end(), [&](const Constraint& c) {
        return c.type == ConstraintType::PointOnCurve && c.refs == std::vector<Id>{left.p1, cut};
    }));
    EXPECT_TRUE(solve(s).converged);

    // Cutting the middle out of that leaves two parts of the one ellipse.
    s.addLine(-6, -0.5, 0, -0.5);
    s.addLine(-6, 0.5, 0, 0.5);
    ASSERT_TRUE(trim(s, e, {-6, 0}));
    int parts = 0;
    for (const Curve& c : s.curves()) {
        if (c.type == CurveType::Ellipse) {
            ++parts;
            EXPECT_LT(strayFrom(*splineOf(s, c), whole), 1e-9);
        }
    }
    EXPECT_EQ(parts, 2);
    const SolveResult r = solve(s);
    EXPECT_TRUE(r.converged);
    EXPECT_TRUE(r.conflicting.empty());

    // A conic: each part is a conic on the old curve.
    Sketch k;
    const Id conic = k.addConic({0, 0}, {4, 8}, {10, 0}, 0.35);
    const BSpline before = *splineOf(k, *k.curve(conic));
    k.addLine(3, -1, 3, 9);
    k.addLine(7, -1, 7, 9);
    ASSERT_TRUE(trim(k, conic, {5, 4}));
    int conics = 0;
    for (const Curve& c : k.curves()) {
        if (c.type == CurveType::Conic) {
            ++conics;
            EXPECT_LT(strayFrom(*splineOf(k, c), before), 1e-9);
        }
    }
    EXPECT_EQ(conics, 2);
    EXPECT_NEAR(pointOf(k, k.curve(conic)->p2).x, 3.0, 1e-9);
    ASSERT_TRUE(trim(k, conic, {0.5, 0.5}));
    EXPECT_NEAR(pointOf(k, firstOf(k, CurveType::Conic)->p1).x, 7.0, 1e-9); // the first part was the one left
    EXPECT_TRUE(solve(k).converged);

    // Extending is for lines and arcs.
    Sketch x;
    const P2 from{6, 1}, to{0, 3};
    const Id open = x.addEllipse({0, 0}, {6, 0}, 3, &from, &to);
    x.addLine(-8, -5, -8, 5);
    EXPECT_FALSE(extend(x, open, pointOf(x, x.curve(open)->p2)));
}

TEST(SketchEllipses, MirrorOffsetAndFile) {
    Sketch s;
    const Id axis = s.addLine(0, -10, 0, 10);
    s.addRelation(ConstraintType::Fix, {axis});
    const P2 from{7, 1}, to{4, 3};
    const Id e = s.addEllipse({4, 1}, {4 + 3 * std::cos(0.5), 1 + 3 * std::sin(0.5)}, 1.5, &from, &to);
    const Id k = s.addConic({1, 0}, {3, 5}, {6, -1}, 0.3);
    const std::vector<Id> copies = mirror(s, {e, k}, axis);
    ASSERT_EQ(copies.size(), 2u);
    auto mirrored = [&](Id from, Id to) {
        const auto a = splineOf(s, *s.curve(from)), b = splineOf(s, *s.curve(to));
        for (int i = 0; i <= 8; ++i) {
            const P2 p = a->at(a->first() + (a->last() - a->first()) * i / 8.0);
            EXPECT_LT(length(b->at(b->closest({-p.x, p.y})) - P2{-p.x, p.y}), 1e-9);
        }
    };
    {
        SCOPED_TRACE("made");
        mirrored(e, copies[0]);
        mirrored(k, copies[1]);
    }
    const SolveResult r = solve(s);
    ASSERT_TRUE(r.converged);
    EXPECT_TRUE(r.conflicting.empty());
    EXPECT_TRUE(r.redundant.empty());
    {
        SCOPED_TRACE("solved");
        mirrored(e, copies[0]);
    }
    // The copies follow: turn the original and solve.
    s.addRelation(ConstraintType::Fix, {s.curve(e)->center});
    s.point(s.curve(e)->points[0])->y += 0.4;
    ASSERT_TRUE(solve(s).converged);
    mirrored(e, copies[0]);

    // Offset: 1 mm off an ellipse all round.
    Sketch o;
    const Id src = o.addEllipse({0, 0}, {8, 0}, 4);
    const std::vector<Id> made = offset(o, {src}, 1.0);
    ASSERT_EQ(made.size(), 1u);
    std::vector<P2> pts;
    splineOf(o, *o.curve(made[0]))->sample(16, pts);
    for (const P2& p : pts) {
        EXPECT_NEAR(distanceToCurve(o, *o.curve(src), p), 1.0, 2e-3);
    }

    // The file keeps them.
    Sketch back;
    std::string error;
    ASSERT_TRUE(Sketch::fromJson(nlohmann::json::parse(s.toJson().dump()), back, &error)) << error;
    EXPECT_EQ(back, s);
    expectNear(splineOf(back, *back.curve(k))->at(0.3), splineOf(s, *s.curve(k))->at(0.3), 1e-12);
    nlohmann::json j = s.toJson();
    for (auto& c : j["curves"]) {
        if (c["type"] == "conic") {
            c["rho"] = 1.5;
        }
    }
    EXPECT_FALSE(Sketch::fromJson(j, back, &error));
    j = s.toJson();
    for (auto& c : j["curves"]) {
        if (c["type"] == "ellipse") {
            c["points"] = std::vector<Id>{c["points"][0].get<Id>()};
        }
    }
    EXPECT_FALSE(Sketch::fromJson(j, back, &error));
}

