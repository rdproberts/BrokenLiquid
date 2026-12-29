#pragma once

#include "bench/LayoutFixture.h"
#include "board/Check.h"

namespace bl::bench {

// 500 parts and 20,000 tracks, and somebody drawing a track across them.
struct CheckBoard {
    board::Design design = boardOf(500);
    QUuid net;

    CheckBoard() {
        route(design, 21'000);
        net = design.circuit.nets.front().id;
    }

    struct Result {
        int stops = 0, wrong = 0;
    };
    // As the pointer moves: how far it gets, and whether that is allowed; then the straight way there, and all that is wrong with it.
    static constexpr int kFrames = 200;
    Result draw(const board::Check& check) const {
        Result result;
        for (int i = 0; i < kFrames; ++i) {
            board::Track track{.id = idOfTrack(), .net = net, .from = {6'000'000 + i % 20 * 12'000'000, 6'000'000}};
            track.to = track.from + Point{(i % 7 - 3) * 10'000'000, 5'000'000 + i * 500'000};
            result.wrong += !check.of(track).empty();
            const auto stop = check.reach(track);
            result.stops += stop.by.has_value();
            track.to = stop.at;
            result.wrong += stop.at != track.from && !check.of(track).empty() ? 1000 : 0;
        }
        return result;
    }
    static bool right(Result result) { return result.stops > kFrames / 2 && result.stops == result.wrong; }

private:
    static QUuid idOfTrack() { return QUuid(QStringLiteral("{11111111-2222-3333-4444-555555555555}")); }
};

} // namespace bl::bench
