#include "planar/Point.h"

#include <cmath>
#include <numbers>

namespace bl::planar {

std::int64_t fromMm(double mm) { return std::llround(mm * static_cast<double>(kPerMm)); }

double toMm(std::int64_t length) { return static_cast<double>(length) / static_cast<double>(kPerMm); }

Point turned(Point p, double degrees) {
    const double quarters = degrees / 90.0;
    if (quarters == std::floor(quarters)) {
        switch (static_cast<int>(std::fmod(quarters, 4.0) + 4.0) % 4) {
        case 0: return p;
        case 1: return {-p.y, p.x};
        case 2: return {-p.x, -p.y};
        default: return {p.y, -p.x};
        }
    }
    const double a = degrees * std::numbers::pi / 180.0, c = std::cos(a), s = std::sin(a);
    const auto x = static_cast<double>(p.x), y = static_cast<double>(p.y);
    return {std::llround(x * c - y * s), std::llround(x * s + y * c)};
}

} // namespace bl::planar
