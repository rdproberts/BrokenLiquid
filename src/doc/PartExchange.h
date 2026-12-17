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
// joined. How many curves (`skipped`: the items that are not curves), or -1 with `error` set and the
// sketch as it was when the file cannot be read.
int addOutlineFile(sketch::Sketch& sketch, const QString& path, QString* error, int* skipped = nullptr);

// A part whose one feature is Sketch1 on the Front plane, with the curves of a DXF or SVG file in it
// (`curves`: how many). Nothing, with `error` set, when the file cannot be read.
std::optional<PartModel> partOfOutline(const QString& path, const Units& units, QString* error, int* curves = nullptr);

// Adds bodies for each root, separating loose sheets from solids. Returns the number of bodies.
int addImported(PartModel& model, const kernel::ImportResult& result, const QString& path);

// The colour a body is drawn in (sRGB): its own, else the part's, else the viewer's default.
std::array<double, 3> exportColor(const Body& body, const std::optional<QColor>& partColor);
// The faces that have another colour than the rest of their body.
std::vector<std::pair<TopoDS_Face, QColor>> coloredFaces(const Body& body);
kernel::ExportBody exportBodyOf(const Body& body, const std::optional<QColor>& partColor, bool mesh);

// The visible bodies. `mesh`: as copies, for the formats that write triangles into the shapes.
std::vector<kernel::ExportBody> exportBodiesOf(const PartModel& model, bool mesh);

} // namespace bl::doc
