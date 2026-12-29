#pragma once

#include "route/Path.h"

#include <array>
#include <cmath>

namespace bl::trial {

using Cable = std::array<route::Guide, 12>;

// Two pins, ten clips on a climbing and falling run. The middle clip moves
// sideways while the exit directions and the rest of the clips stay put.
inline Cable cable(int wire, bool moved) {
    Cable guides;
    for (size_t i = 0; i < guides.size(); ++i) {
        const double t = 0.48 * double(i);
        auto& g = guides[i];
        g.point = {40. * i, 22 * std::sin(t), 12 * std::cos(t) + (wire % 20)};
        g.point.y() += wire / 20;
        if (i == 5 && moved) g.point.y() += 6;
        g.direction = route::Vector{40, 10.56 * std::cos(t), -5.76 * std::sin(t)};
    }
    guides.front().straight = 10;
    guides.back().straight = 12;
    *guides.back().direction *= -1;
    return guides;
}

inline constexpr double wanted = 25; // fixture input, mm
inline std::vector<route::Path> harness(bool moved) {
    std::vector<route::Path> paths;
    paths.reserve(200);
    for (int i = 0; i < 200; ++i) paths.push_back(route::fit(cable(i, moved), route::Style::Smooth, wanted));
    return paths;
}

inline bool movedCleanly(const std::vector<route::Path>& paths, double before) {
    if (paths.size() != 200) return false;
    for (size_t i = 0; i < paths.size(); ++i) {
        const auto& p = paths[i];
        if (!p.tight.empty() || !(p.tightest.radius >= wanted) || !(std::abs(p.length - before) > 0.01) ||
            (p.nearest(cable(int(i), true)[5].point).point - cable(int(i), true)[5].point).norm() > 1e-5) return false;
    }
    return true;
}

} // namespace bl::trial
