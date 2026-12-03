#pragma once

// Parts in and out of exchange formats (PLAN.md 9.2): the bodies of a STEP file as a part takes them,
// and a part's bodies as they are exported.

#include "doc/PartModel.h"
#include "kernel/Export.h"
#include "kernel/StepIO.h"

#include <array>
#include <vector>

namespace bl::doc {

// Bodies for the roots of an imported STEP file.
std::vector<Body> bodiesFrom(const kernel::ImportResult& result, const QString& path);

// The colour a body is drawn in (sRGB): the user's, else the imported one, else the viewer's default.
std::array<double, 3> exportColor(const Body& body);

// The visible bodies. `mesh`: as copies, for the formats that write triangles into the shapes.
std::vector<kernel::ExportBody> exportBodiesOf(const PartModel& model, bool mesh);

} // namespace bl::doc
