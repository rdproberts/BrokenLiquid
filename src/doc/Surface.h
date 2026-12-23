#pragma once

#include "doc/PartModel.h"

#include <TopoDS_Wire.hxx>

namespace bl::doc {

// Sheet operations edit the state. A thickened sheet returns a solid for the usual add or cut.
kernel::NamedShape buildSurface(const PartModel& model, Feature& feature, BuildState& state,
                                const TopoDS_Wire& curve, const std::vector<TopoDS_Wire>& rails = {});

std::vector<kernel::NamedShape> surfaceTrimPieces(const PartModel& model, const BuildState& state,
                                                  const SurfaceParams& p, const QUuid& id, bool& repaired, kernel::PieceMarks& marks);

} // namespace bl::doc
