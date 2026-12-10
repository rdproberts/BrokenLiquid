#pragma once

// The 2D geometry of a DXF file as sketch geometry (PLAN.md Phase 7): what other programs draw a
// profile with comes in to be extruded, cut or dimensioned. Lines, circles, arcs, polylines (with
// their arcs) and splines come in as they are; weighted splines as splines through points along
// them, and ellipses as short lines. Blocks are placed where they are inserted. Text, hatches,
// dimensions and the like are left out.

#include "sketch/Sketch.h"

#include <string>
#include <string_view>

namespace bl::sketch {

struct DxfImport {
    int lines = 0;
    int arcs = 0;        // circles included
    int splines = 0;
    int approximated = 0; // ellipses (as many lines) and weighted splines (through points along them)
    int skipped = 0;      // entities that are no 2D geometry
    std::string error;    // empty when the file could be read

    int curves() const { return lines + arcs + splines; }
};

// Adds the geometry of a DXF file (its text, ASCII DXF) to `sketch`, in millimetres (the file's
// $INSUNITS say what its numbers are). Ends that meet are held together by Coincident relations.
// Nothing is added when the file cannot be read.
DxfImport addDxf(Sketch& sketch, std::string_view dxf);

} // namespace bl::sketch
