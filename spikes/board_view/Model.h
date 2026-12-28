#pragma once

#include "board/Scene.h"

namespace bl::view_trial {

enum Layers { bottom, top };
inline constexpr size_t count = 100'000;

// A 400 x 250 mm field of alternating rows, two items per cell.
// The sizes only set the visual load of this synthetic scene.
inline void fill(board::Scene& scene) {
    for (int row = 0; row < 250; ++row) {
        const int layer = row % 2 ? top : bottom;
        for (int col = 0; col < 200; ++col) {
            const planar::Point p{(2 * col - 200) * planar::kPerMm, (row - 125) * planar::kPerMm};
            const planar::Point q = p + planar::Point{1'420'000, col % 2 ? 320'000 : -320'000};
            const QUuid id(static_cast<uint>(row), static_cast<ushort>(col), 1, 0, 0, 0, 0, 0, 0, 0, 0), net(static_cast<uint>(row), 0, 2, 0, 0, 0, 0, 0, 0, 0, 0);
            scene.add({id, net, layer, board::Stroke{p, q, col % 8 ? 160'000 : 20'000}});
            scene.add({id, net, layer, col % 2 ? board::Figure(board::Stroke{p, p, 660'000}) : board::Figure(board::Rounded{p, {700'000, 600'000}, 120'000})});
        }
    }
}

inline planar::Point padAt(int cell) { return {(2 * (cell % 200) - 200) * planar::kPerMm, (cell / 200 - 125) * planar::kPerMm}; }

// Makes one track wider or narrower, and lights up another row.
inline void change(board::Scene& scene, int step) {
    const int number = 2 * (step * 997 % 50'000);
    auto shape = scene.shape(number);
    std::get<board::Stroke>(shape.figure).width = 100'000 + step % 2 * 100'000;
    scene.replace(number, shape);
    scene.mark(board::Lit, {scene.shape(400 * (step % 250)).group});
}

// Asks for changes like the renderer, and counts the bytes.
struct Follower {
    std::map<int, std::pair<board::Seen, board::Seen>> seen;

    size_t follow(const board::Scene& scene) {
        size_t bytes = 0;
        for (const auto& [layer, list] : scene.lists()) {
            for (const auto& u : list.changedItems(seen[layer].first)) bytes += u.count * sizeof(board::Instance);
            for (const auto& u : list.changedMarks(seen[layer].second)) bytes += u.count * sizeof(float);
        }
        return bytes;
    }
};

inline bool valid(const board::Scene& scene) {
    for (const int layer : {bottom, top}) {
        const auto& list = scene.lists().at(layer);
        board::Seen seen;
        if (list.items().size() != count / 2 || list.changedItems(seen) != std::vector<board::Upload>{{0, count / 2}} ||
            !list.changedItems(seen).empty()) return false;
    }
    return scene.size() == count;
}

inline board::Look look() {
    board::Look look;
    look.background = Qt::black;
    look.layers = {{top, QColor(255, 155, 90)}, {bottom, QColor(60, 190, 230), 0.8}};
    return look;
}

} // namespace bl::view_trial
