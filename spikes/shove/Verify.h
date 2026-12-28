#pragma once

#include "Scenes.h"

#include <string>

namespace bl::shove {

// Independent exhaustive check. The solver only compares horizontal bounds.
// Here a track is a chain of capsules and a via is a disc.
struct Piece {
    Point a, b;
    Length radius;
};

inline Length det(Point u, Point v) { return u.x * v.y - u.y * v.x; }

inline double distance(Point p, const Piece& edge) {
    const auto u = p - edge.a, v = edge.b - edge.a;
    const double length2 = static_cast<double>(v.x * v.x + v.y * v.y);
    const auto t = length2 ? std::clamp((u.x * v.x + u.y * v.y) / length2, 0.0, 1.0) : 0.0;
    return std::hypot(u.x - t * v.x, u.y - t * v.y);
}

inline bool separate(const Piece& a, const Piece& b) {
    const auto straddles = [](const Piece& s, const Piece& t) {
        const auto first = det(s.b - s.a, t.a - s.a), last = det(s.b - s.a, t.b - s.a);
        return (first < 0 && last > 0) || (first > 0 && last < 0);
    };
    if (straddles(a, b) && straddles(b, a)) return false;
    const auto nearest = std::min({distance(a.a, b), distance(a.b, b), distance(b.a, a), distance(b.b, a)});
    return nearest + 1e-6 >= a.radius + b.radius + gap; // allow a millionth of a nm for arithmetic
}

inline bool legal(const Path& path) {
    for (size_t i = 1; i < path.size(); ++i) {
        const auto d = path[i] - path[i - 1];
        if (d == Point{} || (d.x && d.y && std::abs(d.x) != std::abs(d.y))) return false;
    }
    return !path.empty();
}

inline std::string verify(const Board& base, Point tip, const Frame& frame) {
    if (frame.tracks.size() != base.size()) return "lost a track";
    std::vector<std::vector<Piece>> all;
    const auto add = [&](const Path& path) {
        auto& pieces = all.emplace_back();
        for (size_t i = 1; i < path.size(); ++i) pieces.push_back({path[i - 1], path[i], wire});
    };
    if (frame.stop != Stop::None) {
        if (frame.tracks != base || !frame.drawing.empty()) return "partial rollback";
    } else {
        if (!legal(frame.drawing) || frame.drawing.front() != Point{} || frame.drawing.back() != tip)
            return "broken drawing";
        add(frame.drawing);
    }
    if (tip == Point{} && frame.tracks != base) return "failed to spring back";
    for (size_t i = 0; i < base.size(); ++i) {
        const auto& old = base[i];
        const auto& track = frame.tracks[i];
        if (old.locked != track.locked || (old.locked && old != track)) return "moved a lock";
        if (!legal(track.path) || track.path.front() != old.path.front() || track.path.back() != old.path.back())
            return "lost an endpoint";
        add(track.path);
        if (old.via.has_value() != track.via.has_value()) return "changed via count";
        if (track.via) {
            if (std::find(track.path.begin(), track.path.end(), *track.via) == track.path.end())
                return "disconnected via";
            all.back().push_back({*track.via, *track.via, viaRadius});
        }
    }
    for (size_t i = 0; i < all.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            for (const auto& a : all[i]) {
                for (const auto& b : all[j]) {
                    if (!separate(a, b)) return "gap between routes " + std::to_string(i) + " and " + std::to_string(j);
                }
            }
        }
    }
    return {};
}

inline bool checked(Scene scene, const Board& base, const std::vector<Point>& tips,
                    const std::vector<Frame>& frames) {
    if (tips.size() != frames.size() || frames.empty()) return false;
    for (size_t i = 0; i < tips.size(); ++i) {
        if (!verify(base, tips[i], frames[i]).empty() || frames[i] != frames[frames.size() - 1 - i]) return false;
    }
    const auto& middle = frames[frames.size() / 2];
    if (scene == Scene::Post || scene == Scene::Locked) return middle.stop == Stop::Fixed;
    if (middle.stop != Stop::None) return false;
    for (size_t i = 0; i < base.size(); ++i) {
        if (middle.tracks[i].path == base[i].path || (base[i].via && middle.tracks[i].via == base[i].via))
            return false;
    }
    return true;
}

} // namespace bl::shove
