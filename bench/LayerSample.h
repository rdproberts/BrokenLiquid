#pragma once

#include "board/GerberView.h"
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

inline void viewerSample(board::GerberView& view) {
    std::string text = "%MOMM*%%FSLAX36Y36*%%ADD10R,1X1*%%TO.N,Test*%D10*";
    for (int i = 0; i < 2000; ++i)
        text += "X" + std::to_string(i % 50 * 2'000'000) + "Y" + std::to_string(i / 50 * 2'000'000) + "D03*";
    auto& layer = view.files.emplace_back();
    layer.role = "Copper,Top";
    layer.plot = fabrication::read::gerber(text + "M02*");
    layer.image = layer.plot.polygons();
}

inline bool viewerReady(const board::GerberView& view) {
    return view.scene.size() == 2000 && view.nets.size() == 1 && view.hits({98'000'000, 78'000'000}, 0).size() == 1;
}

} // namespace bl::bench
