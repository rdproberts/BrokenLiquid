#pragma once

// 2D curves of a drawing (PLAN.md 6.9): lines, arcs and polylines, the only shapes drawing views and
// annotations are made of. The same data goes to the screen, PDF, SVG and DXF. Coordinates are
// mathematical (Y up); in a view they are model millimetres, on a sheet paper millimetres.

#include "sketch/Geometry.h"

#include <limits>
#include <vector>

namespace bl::drawing {

using sketch::P2;

struct Box2 {
    double x0 = std::numeric_limits<double>::max(), y0 = x0, x1 = -x0, y1 = -x0;

    bool isEmpty() const { return x1 < x0 || y1 < y0; }
    double width() const { return isEmpty() ? 0.0 : x1 - x0; }
    double height() const { return isEmpty() ? 0.0 : y1 - y0; }
    P2 middle() const { return {0.5 * (x0 + x1), 0.5 * (y0 + y1)}; }
    void add(P2 p);
    void add(const Box2& b);
    Box2 grown(double by) const;
    Box2 moved(P2 by) const;
    // What p -> p * scale + offset makes of it.
    Box2 placed(double scale, P2 offset) const;
    bool contains(P2 p) const { return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1; }
    bool contains(const Box2& b) const { return b.x0 >= x0 && b.x1 <= x1 && b.y0 >= y0 && b.y1 <= y1; }
    bool overlaps(const Box2& b, double tolerance = 0.0) const;
};

struct Curve2 {
    enum class Type { Line, Arc, Polyline };

    Type type = Type::Line;
    P2 a, b;             // the ends (a closed circle: the same point twice)
    P2 center;           // Arc
    double radius = 0.0; // Arc
    double start = 0.0;  // Arc: radians
    double sweep = 0.0;  // Arc: counter-clockwise, (0, 2 pi]
    std::vector<P2> points; // Polyline, the ends included

    static Curve2 line(P2 a, P2 b);
    static Curve2 arc(P2 center, double radius, double start, double sweep);
    static Curve2 circle(P2 center, double radius);
    static Curve2 polyline(std::vector<P2> points);

    bool isCircle() const; // a full one
    Box2 box() const;
    double length() const;
    P2 at(double t) const; // t from 0 to 1 along it
    // Points along it, never further from it than `deflection`.
    std::vector<P2> tessellate(double deflection) const;
    // What p -> p * scale + offset makes of it.
    Curve2 placed(double scale, P2 offset) const;
    // The part from t0 to t1 (0 <= t0 < t1 <= 1).
    Curve2 part(double t0, double t1) const;
};

double segmentDistance(P2 p, P2 a, P2 b, P2* nearest = nullptr);
double distanceTo(const Curve2& curve, P2 p, P2* nearest = nullptr);

// The parts of a curve inside (or outside) a circle, for detail views.
std::vector<Curve2> clippedToCircle(const Curve2& curve, P2 center, double radius, bool inside = true);

// Straight hatch lines `spacing` apart at `angle` (radians) inside closed loops (a point is inside
// when it is inside an odd number of loops). The lines of one angle and spacing lie on the same
// grid everywhere, so neighbouring regions of one part match up.
std::vector<Curve2> hatch(const std::vector<std::vector<P2>>& loops, double angle, double spacing);

} // namespace bl::drawing
