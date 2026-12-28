#pragma once

#include <compare>
#include <cstdint>

// Flat geometry of circuit boards in whole nanometres: nothing drifts, and equal means equal.
namespace bl::planar {

inline constexpr std::int64_t kPerMm = 1'000'000;

struct Point {
    std::int64_t x = 0, y = 0;

    auto operator<=>(const Point&) const = default;
    Point operator+(Point o) const { return {x + o.x, y + o.y}; }
    Point operator-(Point o) const { return {x - o.x, y - o.y}; }
};

// To the nearest nanometre, halves away from zero.
std::int64_t fromMm(double mm);
double toMm(std::int64_t length);
// Counter-clockwise round (0, 0), to the nearest nanometre. Quarter turns are exact.
Point turned(Point p, double degrees);

} // namespace bl::planar
