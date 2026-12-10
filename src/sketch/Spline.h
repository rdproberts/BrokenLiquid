#pragma once

// B-spline curves behind sketch splines (PLAN.md 12.1): evaluation, interpolation through points,
// and cutting out a part. Plain math on P2 values shared by the sketch operations, the solver and
// the kernel, so all of them see exactly the same curve.

#include "sketch/Sketch.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace bl::sketch {

// A non-rational B-spline: poles.size() + degree + 1 non-decreasing knots. The curve runs over
// [first(), last()]. A closed (periodic) spline is kept unrolled, its first `degree` poles repeated
// at the end and its knots continued with the same spacing, so one evaluation serves both kinds.
struct BSpline {
    int degree = 1;
    std::vector<P2> poles;
    std::vector<double> knots;
    bool closed = false;

    double first() const { return knots[static_cast<size_t>(degree)]; }
    double last() const { return knots[poles.size()]; }
    // Distinct poles of a closed curve (the unrolled copies left out).
    int distinctPoles() const { return static_cast<int>(poles.size()) - (closed ? degree : 0); }
    // A parameter moved into [first, last] (round the curve when it is closed).
    double wrap(double t) const;
    P2 at(double t) const;
    // The first or second derivative with respect to t.
    P2 derivative(double t, int order = 1) const;
    // Parameter of the curve point nearest p.
    double closest(P2 p) const;
    // Points along the curve, `perSpan` segments per knot span and at least `atLeast` in all, with
    // their parameters (the last point is the end; for a closed curve it repeats the start).
    void sample(int perSpan, std::vector<P2>& points, std::vector<double>* params = nullptr, int atLeast = 0) const;
    // Number of knot spans the curve runs over.
    int spans() const;
    // Parameter step for drawing the curve as a polygon: 40 steps to an average span. Regions are
    // sampled this way (sketch/Operations.cpp), and the kernel allows for it.
    double polygonStep() const { return (last() - first()) / std::max(1, spans()) / 40.0; }
};

// Clamped knots with evenly spaced inner knots for `poles` control points, from 0 to poles - degree.
std::vector<double> evenKnots(int poles, int degree);

// The degree a spline is drawn with: what it asks for, within what its points allow.
int effectiveDegree(const Curve& c, int handles = 0);

// The curve of a sketch spline from the positions of its points (in the order of Curve::points)
// and of its tangent handles (null where it has none). Its parameter starts at 0.
BSpline makeSpline(const Curve& c, const std::vector<P2>& points, const P2* startHandle = nullptr,
                   const P2* endHandle = nullptr);

// The same from the sketch, cached: the sketch operations ask for the same curve many times.
std::shared_ptr<const BSpline> splineOf(const Sketch& s, const Curve& c);

// The part of `c` between parameters a < b, as an open clamped spline whose parameter runs from 0
// to b - a. On a closed curve b may lie past last(): the part runs on through the start.
BSpline segment(const BSpline& c, double a, double b);

} // namespace bl::sketch
