#pragma once

#include <array>
#include <string_view>

namespace bl::doc {

// What somebody has put right about a part of a circuit board: that it is no connector, or that it is one, and then also the way
// its wires leave it, in the frame of its footprint: away from the board, or along X or Y. See BoardConnectors.h.
enum class BoardWay { No, Yes, Up, Right, Back, Left, Front };
inline constexpr std::array<std::string_view, 7> boardWayNames{"no", "yes", "up", "+x", "+y", "-x", "-y"}; // in files

} // namespace bl::doc
