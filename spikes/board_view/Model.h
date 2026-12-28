#pragma once

#include "board/DisplayList.h"

namespace bl::view_trial {

inline constexpr board::Layer top{}, bottom{board::LayerKind::Copper, true};
inline constexpr size_t count = 100'000;

// A 400 x 250 mm field of alternating rows, two items per cell.
// The sizes only set the visual load of this synthetic scene.
inline board::DisplayLayers model() {
    board::DisplayLayers layers;
    for (int row = 0; row < 250; ++row) {
        auto& list = layers[row % 2 ? top : bottom];
        for (int col = 0; col < 200; ++col) {
            const planar::Point p{(2 * col - 200) * planar::kPerMm, (row - 125) * planar::kPerMm};
            const planar::Point q = p + planar::Point{1'420'000, col % 2 ? 320'000 : -320'000};
            list.add(board::Instance::line(p, q, col % 8 ? 160'000 : 20'000));
            list.add(col % 2 ? board::Instance::disc(p, 660'000)
                             : board::Instance::box(p, {700'000, 600'000}, 120'000));
        }
    }
    return layers;
}

inline bool valid(board::DisplayLayers& layers) {
    for (const auto layer : {bottom, top}) {
        auto& list = layers.at(layer);
        if (list.items().size() != count / 2 ||
            list.takeChanges() != std::vector<board::Upload>{{0, count / 2}} ||
            !list.takeChanges().empty()) return false;
    }
    return true;
}

} // namespace bl::view_trial
