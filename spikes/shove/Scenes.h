#pragma once

#include "Shove.h"

#include <array>

namespace bl::shove {

enum class Scene { Eight, Dense, Post, Corner, Locked };
inline constexpr std::array scenes{Scene::Eight, Scene::Dense, Scene::Post, Scene::Corner, Scene::Locked};

inline const char* name(Scene scene) {
    switch (scene) {
    case Scene::Eight: return "eight";
    case Scene::Dense: return "dense";
    case Scene::Post: return "post";
    case Scene::Corner: return "corner";
    case Scene::Locked: return "locked";
    }
    return "";
}

inline Board fixture(Scene scene) {
    Board board;
    const int count = scene == Scene::Dense ? 32 : 8;
    const Length pitch = scene == Scene::Dense ? 620'000 : 850'000;
    for (int i = 0; i < count; ++i) {
        const auto x = 2 * mm + i * pitch;
        const bool post = scene == Scene::Post && i == 0;
        const auto bend = scene == Scene::Corner && i == count - 1 ? 5 * mm : 0;
        Track track{{{x, -20 * mm}, {x + bend, 20 * mm}}, x, std::nullopt,
                    post || (scene == Scene::Locked && i == 5)};
        if (post || i == 2 || i == 6) track.via = Point{x, 0};
        place(track, x);
        board.push_back(std::move(track));
    }
    return board;
}

inline std::vector<Point> motion() {
    std::vector<Point> tips;
    for (int i = 0; i <= 120; ++i) {
        const int step = 60 - std::abs(i - 60);
        tips.push_back({step * 160'000, step * 30'000});
    }
    return tips;
}

inline std::vector<Frame> sweep(const Stroke& stroke, const std::vector<Point>& tips) {
    std::vector<Frame> frames;
    frames.reserve(tips.size());
    for (auto tip : tips) frames.push_back(stroke.preview(tip));
    return frames;
}

} // namespace bl::shove
