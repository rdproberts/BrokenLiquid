#pragma once

#include "doc/PartModel.h"

#include <TopoDS_Wire.hxx>

namespace bl::doc {

void buildSurface(const PartModel& model, Feature& feature, BuildState& state, const TopoDS_Wire& curve);

} // namespace bl::doc
