#pragma once

// The outlines of an SVG drawing as sketch geometry (PLAN.md 12.1): logos, lettering made into
// paths and shapes drawn in a vector editor come in to be extruded, cut or engraved. Paths (lines,
// Bezier curves, arcs), rectangles (rounded too), circles, ellipses, lines, polylines and polygons
// come in exactly, through the transforms of their groups: straight pieces as lines, Bezier curves
// as control splines of their degree, arcs as arcs or partial ellipses. Copies (use) of elements and
// symbols of the same file come in where they stand. Text, pictures, and what other references draw
// (clip paths, masks, markers, patterns) are left out.

#include "sketch/Sketch.h"

#include "sketch/LeftOut.h"

#include <string>
#include <string_view>

namespace bl::sketch {

struct SvgImport {
    int lines = 0;
    int arcs = 0; // circles included
    int splines = 0;
    int ellipses = 0; // whole and partial
    LeftOut leftOut;  // text, pictures and copies of what is not in the file
    std::string error; // empty when the file could be read

    int curves() const { return lines + arcs + splines + ellipses; }
};

// Adds the outlines of an SVG drawing (its text) to `sketch`, in millimetres: the file's origin on
// the sketch's, y turned to point up (a page drawn from its top-left corner comes in below the x
// axis). A unit of the drawing is what its width and height (mm, cm, in, pt, pc, px) give its
// viewBox, or a pixel, 1/96 inch. Ends that meet are held together by Coincident relations.
// Nothing is added when the file cannot be read or has nothing to add.
SvgImport addSvg(Sketch& sketch, std::string_view svg);

} // namespace bl::sketch
