#pragma once

// Parts in and out of exchange formats (PLAN.md 9.2): the bodies of a STEP, IGES or BREP file as a part
// takes them, and a part's bodies as they are exported.

#include "doc/PartModel.h"
#include "kernel/Export.h"
#include "kernel/Import.h"

#include <QString>

#include <array>
#include <optional>
#include <vector>

namespace bl::doc {

// The files the program can read besides its own, for a file dialog: "*.step *.stp *.iges ...".
QString importPatterns();
bool isImportFile(const QString& path);
// A 2D drawing a sketch is made of: DXF or SVG.
bool isOutlineFile(const QString& path);

// Adds the curves of a DXF or SVG file to `sketch`, in millimetres at its origin, ends that meet
// joined. How many curves (`notes`: what was left out, and a unit taken for granted, to be told; empty when there
// is nothing), or -1 with `error` set and the sketch as it was when the file cannot be read.
int addOutlineFile(sketch::Sketch& sketch, const QString& path, QString* error, QString* notes = nullptr);

// A part whose one feature is Sketch1 on the Front plane, with the curves of a DXF or SVG file in it
// (`curves`: how many; `notes` as above). Nothing, with `error` set, when the file cannot be read.
std::optional<PartModel> partOfOutline(const QString& path, const Units& units, QString* error, int* curves = nullptr,
                                       QString* notes = nullptr);

// Adds bodies for each root, separating loose sheets from solids, and one for each component of an assembly.
// Returns the number of bodies.
int addImported(PartModel& model, const kernel::ImportResult& result, const QString& path);

// The colour a body is drawn in (sRGB): its appearance's or its own, else the part's, else the viewer's default.
std::array<double, 3> exportColor(const Body& body, const PartModel& part);
// The faces that have another colour than the rest of their body.
std::vector<std::pair<TopoDS_Face, QColor>> coloredFaces(const Body& body);
kernel::ExportBody exportBodyOf(const Body& body, const PartModel& part, bool mesh);

// The visible bodies. `mesh`: as copies, for the formats that write triangles into the shapes.
std::vector<kernel::ExportBody> exportBodiesOf(const PartModel& model, bool mesh);

} // namespace bl::doc
