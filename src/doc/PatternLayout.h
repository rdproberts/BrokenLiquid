#pragma once

#include "doc/PartModel.h"

namespace bl::doc {

// The copies: a number each keeps, which its faces are named after, and how the original gets there.
using PatternMoves = std::vector<std::pair<std::int64_t, gp_Trsf>>;

std::optional<PatternMoves> layoutPattern(const PatternParams& p, const BuildState& state,
                                          const PartModel& model, QString* why, bool* repaired = nullptr);

} // namespace bl::doc
