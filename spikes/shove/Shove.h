#pragma once

#include "planar/Point.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace bl::shove {

using planar::Point;
using Length = std::int64_t;
using Path = std::vector<Point>;

// The initial drawing values in ELECTRICAL.md 5.9, in whole nanometres.
// All other sizes below describe synthetic fixtures only.
inline constexpr Length mm = planar::kPerMm;
inline constexpr Length wire = mm / 10, viaRadius = 3 * mm / 10, gap = mm / 5;
inline constexpr Length window = 3 * mm;

struct Track {
    Path path;
    Length spine;
    std::optional<Point> via;
    bool locked = false;
    bool operator==(const Track&) const = default;

    Length radius() const { return via ? viaRadius : wire; }
};

using Board = std::vector<Track>; // channel order, left to right

// The middle of a track can translate. Pay for that movement with a 45 degree
// lead at each fixed terminal. Leave a straight section across the cursor band.
inline bool place(Track& track, Length x) {
    const Point a = track.path.front(), b = track.path.back();
    const Point enter{x, a.y + std::abs(x - a.x)}, leave{x, b.y - std::abs(x - b.x)};
    if (enter.y > -window || leave.y < window) return false;
    track.path = {a};
    if (enter != a) track.path.push_back(enter);
    if (track.via) {
        track.via->x = x;
        track.path.push_back(*track.via);
    }
    if (leave != b) track.path.push_back(leave);
    track.path.push_back(b);
    track.spine = x;
    return true;
}

enum class Stop { None, Fixed, Depth, NoRoom };

struct Frame {
    Board tracks;
    Path drawing;
    Stop stop = Stop::None;
    bool operator==(const Frame&) const = default;
};

// Original channel experiment, ADR 0023. Pass a required left boundary to
// the next spine. A via reserves its full width throughout the cursor band.
// A failed branch is private to this proposal and can simply be discarded.
inline Stop push(Board& tracks, size_t i, Length boundary, int remaining) {
    if (i == tracks.size()) return Stop::None;
    auto& next = tracks[i];
    const Length x = boundary + gap + next.radius();
    if (x <= next.spine) return Stop::None;
    if (next.locked) return Stop::Fixed;
    if (remaining == 0) return Stop::Depth;
    if (!place(next, x)) return Stop::NoRoom;
    return push(tracks, i + 1, x + next.radius(), remaining - 1);
}

class Stroke {
public:
    explicit Stroke(Board board) : m_saved{std::move(board), {}} {}

    Frame preview(Point tip, int depth = 40) const {
        auto frame = m_saved;
        if (!frame.drawing.empty() || tip.x < 0 || std::abs(tip.y) > window || depth < 0) {
            frame.stop = Stop::NoRoom;
            return frame;
        }
        const auto stop = push(frame.tracks, 0, tip.x + wire, depth);
        if (stop != Stop::None) return {m_saved.tracks, {}, stop};

        frame.drawing.push_back({});
        const auto diagonal = std::min(tip.x, std::abs(tip.y));
        const Point turn{diagonal, tip.y < 0 ? -diagonal : diagonal};
        if (turn != Point{} && turn != tip) frame.drawing.push_back(turn);
        if (tip != Point{}) frame.drawing.push_back(tip);
        return frame;
    }

    bool click(Point tip) {
        auto frame = preview(tip);
        if (frame.stop != Stop::None || frame.drawing.size() < 2) return false;
        m_saved = std::move(frame);
        return true;
    }

    const Frame& saved() const { return m_saved; }

private:
    Frame m_saved;
};

} // namespace bl::shove
