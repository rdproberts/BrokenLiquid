#pragma once

#include "board/FootprintEdit.h"

namespace bl::bench {

// A grid with the alternate rows counted back, as on a folded strip.
inline board::FootprintEdit footprintGrid() {
    board::FootprintEdit edit("Grid");
    board::Pad pad{.shape = board::PadShape::Circle, .size = {500000, 500000}};
    edit.pattern(pad, {.columns = 20, .rows = 20, .pitch = {1000000, 1000000}, .prefix = "A", .snake = true});
    edit.dimension(0, 1, 1.1);
    edit.undo();
    return edit;
}

inline bool gridFits(const board::FootprintEdit& edit) {
    return edit.drawing().pads.size() == 400 && edit.pad(39).number == "A40" &&
           edit.pad(39).at == planar::Point{0, 1000000} && edit.measure(0, 1) == 1.;
}
} // namespace bl::bench
