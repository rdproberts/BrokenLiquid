#pragma once

#include "doc/BoardShape.h"

#include <memory>

namespace bl::trial {

// A small interface card. The second revision clips the far corner, moves
// the socket, adds a fixing and removes a resistor.
inline std::shared_ptr<doc::BoardShape> card(bool revised) {
    constexpr auto mm = planar::kPerMm;
    auto b = std::make_shared<doc::BoardShape>();
    b->thickness = 1'600'000;
    b->outline = {{"1", {}, {60 * mm, 0}},
                  {"2", {60 * mm, 0}, {60 * mm, 40 * mm}},
                  {"3", {60 * mm, 40 * mm}, {0, 40 * mm}},
                  {"4", {0, 40 * mm}, {}}};
    b->holes = {{"H3", {5 * mm, 5 * mm}, 3 * mm, true}};
    if (revised) {
        b->outline[1].end.y -= 5 * mm;
        b->outline[2].start.x -= 5 * mm;
        b->outline.insert(b->outline.begin() + 2, doc::BoardShape::Edge{"5", {60 * mm, 35 * mm}, {55 * mm, 40 * mm}});
        b->holes.insert(b->holes.begin(), {"H4", {50 * mm, 35 * mm}, 4 * mm, false});
    } else {
        b->placements.push_back({"R1", "100", {20 * mm, 10 * mm}, 90, true, mm, {-mm, -mm}, {mm, mm}});
    }
    b->placements.push_back({"J1", "Socket", {(revised ? 32 : 25) * mm, 30 * mm}, 0, false, 6 * mm,
                             {-4 * mm, -2 * mm}, {4 * mm, 2 * mm}, "socket", {{"1", "Supply", {mm, 0}}}});
    return b;
}

} // namespace bl::trial
