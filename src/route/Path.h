#pragma once

#include <Eigen/Geometry>

#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace bl::route {

using Vector = Eigen::Vector3d;

// Millimetres. At a pin direction points into the route, at a clip along travel.
// A directed clip has the given straight length on each side.
struct Guide {
    Vector point;
    std::optional<Vector> direction;
    double straight = 0;
};

enum class Style { Smooth, Straight };

struct Sample {
    Vector point = Vector::Zero(), tangent = Vector::Zero();
    double radius = std::numeric_limits<double>::infinity(); // straight
    double distance = 0; // along the route from the first pin
};

// The exact pieces for a later sweep. All parameters run from zero to one.
struct Span {
    enum Kind { Line, Arc, Cubic } kind = Line;
    Vector start, end;
    Vector control1 = Vector::Zero(), control2 = Vector::Zero(); // cubic
    Vector centre = Vector::Zero(), normal = Vector::Zero(); // arc
    double angle = 0; // radians about normal
    double offset = 0, length = 0;
    size_t from = 0, to = 0; // bounding guides, independent of drawing subdivisions

    Sample at(double t) const;
};

struct Path {
    std::vector<Span> spans;
    double length = 0;
    double turning = 0, leastTurning = 0; // radians, actual and lower bound
    Sample tightest;
    std::vector<Sample> tight; // worst point of each piece below the requested radius

    // At a join the smaller of the two radii applies. Distance clamps to the path.
    Sample at(double distance) const;
    Sample nearest(const Vector& point) const;
    std::vector<Vector> polyline(double tolerance) const; // maximum chord error in mm
};

// Straight rounds the construction corners. Smooth interpolates all the guides.
// Throws std::invalid_argument on unusable input. A tight bend still gives a path.
Path fit(std::span<const Guide> guides, Style style, double radius);

} // namespace bl::route
