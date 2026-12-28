#pragma once

#include "board/Idf.h"

#include <array>
#include <stdexcept>
#include <string_view>

namespace bl::board::idf::fields {

inline constexpr std::array units{"MM", "THOU"};
inline constexpr std::array owners{"UNOWNED", "MCAD", "ECAD"};
inline constexpr std::array sides{"TOP", "BOTTOM", "BOTH", "INNER", "ALL"};
inline constexpr std::array statuses{"PLACED", "UNPLACED", "MCAD", "ECAD"};
inline constexpr std::array areas{"OTHER_OUTLINE", "ROUTE_OUTLINE", "PLACE_OUTLINE", "ROUTE_KEEPOUT",
                                  "VIA_KEEPOUT", "PLACE_KEEPOUT", "PLACE_REGION"};

inline constexpr Length limit = 1'000'000'000'000; // keep nm conversion exact to the nearest unit
inline Length scale(Unit unit) { return unit == Unit::Mm ? planar::kPerMm : 25'400; }

inline void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

template <class Enum, size_t N> std::string word(Enum value, const std::array<const char*, N>& names) {
    require(static_cast<size_t>(value) < N, "Invalid IDF keyword.");
    return names[static_cast<size_t>(value)];
}

// Twice the area of a closed loop with its arcs, in nm²: positive when it runs anticlockwise.
double turned(const Loop& loop);
void check(const Loop& loop);
void check(const Area& area);
void check(const Header& header);

} // namespace bl::board::idf::fields
