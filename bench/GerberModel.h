#pragma once

#include "fabrication/Gerber.h"

namespace bl::bench {

inline fabrication::gerber::Layer strokeLayer() {
    fabrication::gerber::Layer layer;
    layer.objects.reserve(50'000);
    for (int y = 0; y < 200; ++y) {
        for (int x = 0; x < 250; ++x) {
            const planar::Point p{x * planar::kPerMm, y * planar::kPerMm};
            layer.objects.emplace_back(fabrication::gerber::Stroke{p, p + planar::Point{600'000, 0}, 100'000});
        }
    }
    return layer;
}

inline bool allStrokes(const std::string& data) {
    size_t count = 0;
    for (size_t i = 0; (i = data.find("D01*", i)) != std::string::npos; i += 4) ++count;
    return count == 50'000 && data.ends_with("X249600000Y199000000D01*\nM02*\n") &&
           data.find("%ADD11") == std::string::npos;
}

} // namespace bl::bench
