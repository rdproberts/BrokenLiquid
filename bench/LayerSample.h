#pragma once

#include "fabrication/read/Gerber.h"

namespace bl::bench {

// Hand-built plot data, independent of the fabrication writer.
inline std::string layerSample() {
    std::string file = "%MOMM*%%FSLAX36Y36*%%ADD17C,0.3*%D17*\n";
    for (int i = 0; i < 50'000; ++i) {
        file += "X" + std::to_string(i % 500 * 500'000) + "Y" + std::to_string(i / 500 * 500'000) + "D03*\n";
    }
    return file + "M02*\n";
}

inline bool completeLayer(const fabrication::read::Plot& plot) {
    return plot.unknown.empty() && plot.shapes.size() == 50'000 && plot.shapes.front().diameter == 300'000 &&
           plot.shapes.back().at == planar::Point{249'500'000, 49'500'000};
}

} // namespace bl::bench
