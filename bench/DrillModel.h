#pragma once

#include "fabrication/Production.h"

#include <algorithm>

namespace bl::bench {

inline std::vector<fabrication::DrillHit> drillGrid() {
    std::vector<fabrication::DrillHit> result;
    for (int y = 0; y < 100; ++y) {
        for (int x = 0; x < 100; ++x) {
            const planar::Point at{x * 3'000'000, y * 3'000'000};
            result.push_back({300'000 + 100'000 * (x % 4), y % 2 == 0, at, {}});
        }
    }
    return result;
}

inline bool allHoles(const fabrication::DrillFiles& files) {
    const auto complete = [](const std::string& data) {
        return std::count(data.begin(), data.end(), 'X') == 5000 && data.ends_with("M30\n") &&
               data.find("T04C0.600\n") != data.npos;
    };
    return complete(files.plated) && complete(files.unplated);
}

} // namespace bl::bench
