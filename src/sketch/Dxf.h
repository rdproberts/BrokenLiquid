#pragma once

// The 2D geometry of a DXF file as sketch geometry (PLAN.md Phase 7): what other programs draw a
// profile with comes in to be extruded, cut or dimensioned. Lines, circles, arcs and polylines (with
// their arcs) come in as they are; ellipses and splines as short lines along them. Blocks are placed
// where they are inserted. Text, hatches, dimensions and the like are left out.

#include "sketch/Sketch.h"

#include <string>
#include <string_view>

namespace bl::sketch {

struct DxfImport {
    int lines = 0;
    int arcs = 0;        // circles included
    int approximated = 0; // ellipses and splines, each as many lines
    int skipped = 0;      // entities that are no 2D geometry
    std::string error;    // empty when the file could be read

    int curves() const { return lines + arcs; }
};

// Adds the geometry of a DXF file (its text, ASCII DXF) to `sketch`, in millimetres (the file's
// $INSUNITS say what its numbers are). Ends that meet are held together by Coincident relations.
// Nothing is added when the file cannot be read.
DxfImport addDxf(Sketch& sketch, std::string_view dxf);

} // namespace bl::sketch
