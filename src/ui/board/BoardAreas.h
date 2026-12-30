#pragma once

#include "doc/PartModel.h"

#include <AIS_InteractiveObject.hxx>

namespace bl::ui {

using AreaBlocks = std::vector<Handle(AIS_InteractiveObject)>;
AreaBlocks boardAreaBlocks(const doc::PartModel& model);

} // namespace bl::ui
