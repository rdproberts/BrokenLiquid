#pragma once

// Where new parts wait until somebody places them: beside the board, page by page, and those of a page about as they are drawn there.

#include "board/Design.h"

#include <vector>

namespace bl::board {

struct PartUse;

// The id of the placement of a part that comes on the board this way: always the same one.
QUuid placementId(const PartUse& part);

// Puts these parts next to the board, on the top side and not turned. No part lies on another, on the board or on anything that is
// there already. Returns the new placements; a part for which there is no room, or no footprint, is left out.
std::vector<QUuid> placeBeside(Design& design, const std::vector<PartUse>& parts);

} // namespace bl::board
