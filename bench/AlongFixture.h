#pragma once
#include "route/Along.h"

namespace bl::bench {
struct LoomPaths {
    std::vector<route::Stretch> paths;
    std::vector<route::Lead> wires;
};
inline LoomPaths loomPaths() {
    LoomPaths model;
    auto node = [](int x, int y) { return route::Guide{{x * 40., y * 50., 0.}}; };
    for (int line = 0; line < 10; ++line) {
        for (int i = 0; i < 21; ++i)
            model.paths.push_back({node(i, line), node(i + 1, line), 16});
        if (line)
            for (int i = 1; i <= 10; ++i)
                model.paths.push_back({node(i * 2, line), node(i * 2, line - 1), 16});
        for (int i = 0; i < 20; ++i)
            model.wires.push_back({node(0, line), node(21, line), 1.5, 4});
    }
    return model;
}
inline bool allAlong(const route::Allocation& result) {
    if (result.courses.size() != 200 || result.occupied.size() != 300)
        return false;
    for (const auto& path : result.courses)
        if (!path.problem.empty() || path.way.size() != 21 || std::abs(path.length - 840) > 1e-6)
            return false;
    for (double size : result.occupied)
        if (size > 16)
            return false;
    return true;
}
} // namespace bl::bench
