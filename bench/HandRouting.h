#pragma once

#include "bench/CheckBoard.h"
#include "board/BoardDocument.h"
#include "board/HandRoute.h"

namespace bl::bench {

// Sweep the pointer past 500 components. Only the live path changes.
inline std::pair<int, int> handStroke(const CheckBoard& model, const board::Check& rules) {
    int reached = 0, stops = 0;
    for (int i = 0; i < 500; ++i) {
        board::Track t{.net = model.net, .from = {-2'000'000, -2'000'000}, .to = {i * 500'000, 65'000'000}};
        const auto step = board::stroke(rules, t, board::PathStyle::Octilinear, false);
        reached += step.end != t.from;
        stops += step.by.has_value();
    }
    return {reached, stops};
}

// A piece of a track dragged to and fro among 21,000 others: each place the pointer comes by is looked at as it would be made.
inline int handDrag(const board::BoardDocument& board, const QUuid& piece) {
    const board::Track t = *board.design().layout.tracks.find(piece);
    const board::Point middle{(t.from.x + t.to.x) / 2, (t.from.y + t.to.y) / 2};
    int looked = 0;
    for (int i = 0; i < 100; ++i) {
        const auto edit = board::dragCopper(board, piece, middle, middle + board::Point{i * 3'000, i * 2'000}, 1'000);
        looked += !edit.tracks.empty() || !edit.problem.isEmpty();
    }
    return looked;
}

} // namespace bl::bench
