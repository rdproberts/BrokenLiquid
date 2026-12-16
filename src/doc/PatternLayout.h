#pragma once

#include "doc/PartModel.h"

namespace bl::doc {

using PatternMoves = std::vector<std::pair<int, gp_Trsf>>;

std::optional<PatternMoves> layoutPattern(const PatternParams& p, const BuildState& state,
                                          const PartModel& model, QString* why, bool* repaired = nullptr);

} // namespace bl::doc
