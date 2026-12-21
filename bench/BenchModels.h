#pragma once

// The models the benchmarks time (PLAN.md 11.3). One definition of each, shared by the benchmark
// runner (bench/main.cpp), the performance tests (tests/test_performance.cpp) and the app's
// --bench mode, so all three measure the same thing.

#include "doc/PartModel.h"
#include "sketch/Sketch.h"

#include <QUuid>

#include <cstddef>
#include <functional>

namespace bl::bench {

doc::PartModel scannedBlock();
doc::Comparison fitBlock(doc::PartModel& model);
QUuid addSketch(doc::PartModel& m, double z, const std::function<void(sketch::Sketch&)>& draw);

// A plate cols x rows x 5 mm (20 mm a cell) with a round hole (radius 4) cut through at (10, 10),
// or a pin (10 mm tall) standing there, patterned in a grid. Not yet built.
struct Plate {
    doc::PartModel model;
    QUuid plate, cut, pattern;
};
Plate platePattern(int cols, int rows, bool pins = false);

// The perforated plate and uncut stock for draft and deviation checks.
std::pair<TopoDS_Shape, TopoDS_Shape> analysisPlate();
doc::PartModel sheetEnclosure(); // four upstanding walls with turned-back rims
doc::PartModel weldTable(); // mitred rails, legs, corner plates and feet
doc::PartModel plasticHousing(); // lip, four ribbed bosses and two snap hooks

// Adds a fillet of `radius` on the top rim of every hole of a built plate of holes (one edge
// reference to resolve per hole). Returns the fillet's id; `rims`: how many edges it got.
QUuid addRimFillet(doc::PartModel& built, double radius, std::size_t* rims = nullptr);

// A side x side grid of rectangles, each with its relations and two dimensions: fully defined.
// Apart, each rectangle's corner is fixed; joined, each corner is dimensioned from the rectangle
// before it, so the whole sketch is one block of equations.
sketch::Sketch rectangleGrid(int side, bool joined);

// One closed outline of `sides` short lines on a circle of `radius` (a traced or imported profile).
sketch::Sketch polygonOutline(int sides, double radius = 50.0);

// An n x n grid of separate 5 mm squares, 10 mm apart (a perforated sheet).
sketch::Sketch squareGrid(int n);
// The same squares as four bare lines each, with no relations, as a drawing read from a file has
// them. Clear of the origin, so Add Relations finds four joins and four levels per square.
sketch::Sketch bareSquares(int n);

// PLAN.md 11.2: a plate, then 24 sketches each with a hole cut through or a pin standing on the
// top, in turn: 50 features, each a boolean on a body with more faces than the last. Not yet built.
struct FiftyFeatures {
    doc::PartModel model;
    QUuid plate;
};
FiftyFeatures fiftyFeaturePart();

// One sketch of an outline with n x n circles (radius 3, 10 mm apart) inside, extruded 2 mm: one
// face with n * n holes. Not yet built.
doc::PartModel perforatedSheet(int n);
bool finishSheet(doc::PartModel& model, const QString& path);

// A part with one sketch: an outline and n x n circles, each with its radius dimension (for
// saving, opening and solving large sketches).
doc::PartModel circlesSketchPart(int n);

// n profiles side by side, each a base line and two sides closed by a curve through five points,
// tangent to its right side and held by its ends: a sketch of splines and their relations to solve.
sketch::Sketch splineProfiles(int n);

// n profiles side by side, each a base line closed by a conic, with an oval hole (an ellipse) resting on
// a line across it: a sketch of rational curves and their relations to solve.
sketch::Sketch ellipseProfiles(int n);

// n wavy curves through points across and n down, each crossing all the others: (n - 1)^2 closed
// regions between them, all of spline pieces.
sketch::Sketch splineWeave(int n);

// One sketch of an outline with n x n closed curves through six points (blobs, 10 mm apart)
// inside, extruded 2 mm: one face with n * n spline holes. Not yet built.
doc::PartModel splineSheet(int n);

// The split and stretched block used by rebuild.split-scale.full.
doc::PartModel splitScaleBlock();
doc::PartModel editedImport();

// A grid of bores in a plate, with four separate blocks along an arc.
doc::PartModel curveFillPlate();

// Open sheets for the surface rebuild scenario.
doc::PartModel surfaceSheets();
doc::PartModel trimmedSheets();

// Whether every feature of a built model is Ok.
bool allBuilt(const doc::PartModel& built);

} // namespace bl::bench
