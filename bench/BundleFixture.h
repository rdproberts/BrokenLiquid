#pragma once

#include "route/Bundle.h"

#include <vector>

namespace bl::bench {

// A hundred bundles of 3 to 12 wires, 0.8 to 6 mm thick, no two alike.
inline std::vector<std::vector<double>> bundles() {
    std::vector<std::vector<double>> all(100);
    for (size_t i = 0; i < all.size(); ++i) {
        for (size_t k = 0; k < 3 + i % 10; ++k) {
            all[i].push_back(0.8 + 0.1 * static_cast<double>((7 * i + 13 * k * k + i * k) % 53));
        }
    }
    return all;
}

} // namespace bl::bench
