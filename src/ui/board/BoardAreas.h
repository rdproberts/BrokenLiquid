#pragma once

#include "doc/PartModel.h"

#include <AIS_InteractiveObject.hxx>

namespace bl::ui {

using AreaBlocks = std::vector<Handle(AIS_InteractiveObject)>;
AreaBlocks boardAreaBlocks(const doc::PartModel& model, bool ofDesigns); // false: only those of boards made from a file

} // namespace bl::ui
