#pragma once

// The 2D geometry of a DXF file as sketch geometry (PLAN.md Phase 7): what other programs draw a
// profile with comes in to be extruded, cut or dimensioned. Lines, circles, arcs, polylines (with
// their arcs), ellipses and splines come in as they are (circles and arcs stretched by a block's
// scale as ellipses); weighted splines as splines through points along them. Blocks are placed
// where they are inserted. Text, hatches, dimensions and the like are left out.

#include "sketch/Sketch.h"

#include "sketch/LeftOut.h"

#include <string>
#include <string_view>

namespace bl::sketch {

struct DxfImport {
    int lines = 0;
    int arcs = 0;        // circles included
    int splines = 0;
    int ellipses = 0;     // whole and partial
    int approximated = 0; // weighted splines (through points along them)
    LeftOut leftOut;      // entities that are no 2D geometry
    bool unitSaid = false; // the file gives its unit; millimetres otherwise
    std::string error;    // empty when the file could be read

    int curves() const { return lines + arcs + splines + ellipses; }
};

// Adds the geometry of a DXF file (its text, ASCII DXF) to `sketch`, in millimetres (the file's
// $INSUNITS say what its numbers are). Ends that meet are held together by Coincident relations.
// Nothing is added when the file cannot be read.
DxfImport addDxf(Sketch& sketch, std::string_view dxf);

} // namespace bl::sketch
