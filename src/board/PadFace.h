#pragma once

// What a pad is on each layer of the board: its copper there, its opening in the solder mask or in the stencil for the paste, and its
// hole. This is the one place that says so. The layout's picture, the rule check, the board in 3D and the files for the factory
// ask here.

#include "board/Footprint.h"

namespace bl::board {

struct PadFace {
    PadShape shape = PadShape::Rectangle;
    Point at, size;       // size as of a Pad, before it is turned
    double angle = 0.0;   // degrees
    Length corner = 0;    // radius of a rounded one
    planar::Area polygon; // of a polygon: as it lies on the board

    planar::Area area() const;
};
bool isOn(const Pad& pad, Layer layer);                       // on copper also where a hole takes all of it
std::optional<PadFace> faceOf(const Pad& pad, Layer layer); // none: there is nothing

Length maskGrowth(const Pad& pad); // how far its opening in the solder mask goes beyond its copper

struct Bore { // round where both ends are the same, otherwise a slot
    Point from, to;
    Length size = 0;
};
Bore boreOf(const Pad& pad); // of one that has a hole

} // namespace bl::board
