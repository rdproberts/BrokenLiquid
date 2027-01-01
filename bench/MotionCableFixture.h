#pragma once

#include "assembly/CableMotion.h"
#include "bench/RouteFixture.h"

namespace bl::bench {

inline assembly::Recording slideCables(const assembly::AssemblyModel& model, int steps) {
    assembly::Recording recording;
    for (const auto& c : model.components)
        recording.components.push_back(c.id);
    for (int i = 0; i <= steps; ++i) {
        auto& f = recording.frames.emplace_back();
        f.time = double(i) / steps;
        for (const auto& c : model.components)
            f.poses.push_back(c.placement);
        f.poses.front().position.SetX(100 - 20 * f.time);
    }
    return recording;
}

inline bool checkedCables(const std::vector<assembly::MovingCable>& cables) {
    return cables.size() == 10 && std::ranges::all_of(cables, [](const auto& c) {
               return c.samples.size() == 501 && c.shortest == 0 && c.tightest > 0 &&
                      std::abs(c.samples.front().slack - 2) < 1e-6 &&
                      std::abs(c.samples.back().slack - 22) < 1e-6;
           });
}

} // namespace bl::bench
