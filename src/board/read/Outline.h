#pragma once

#include "board/read/BoardFile.h"

namespace bl::board::read {

std::vector<Loop> joinOutline(std::vector<Curve> edges, Length tolerance);

} // namespace bl::board::read
