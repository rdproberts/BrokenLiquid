#pragma once

#include "planar/Fill.h"

#include <array>

namespace bl::bench {

// A synthetic 25 by 20 array of four-pad parts on two sides, with a via per
// part on every layer. All dimensions here are test inputs.
struct FillBoard {
    using Layers = std::array<planar::Area, 4>;
    using Point = planar::Point;
    static constexpr auto mm = planar::kPerMm;

    static Point via(int i) { return {(i % 25) * 5 * mm + 2 * mm, (i / 25) * 5 * mm + 2 * mm}; }
    static Point moved() { return via(0) + Point{900'000, 0}; }

    static planar::Obstacle hole(Point centre) {
        return {planar::Circle{centre, 180'000}, 150'000};
    }

    std::vector<planar::Fill> fills;

    void prepare() {
        fills.clear();
        const auto region = planar::Area::rectangle({}, {125 * mm, 100 * mm});
        for (int layer = 0; layer < 4; ++layer) {
            fills.emplace_back(region, planar::FillRules{120'000});
        }
        for (int i = 0; i < 500; ++i) {
            const auto centre = via(i);
            for (auto& f : fills) f.put(i, hole(centre));
            auto& side = fills[i % 4 == 0 ? 3 : 0];
            for (int j = 0; j < 4; ++j) {
                const Point at = centre + Point{(j % 2 ? 1 : -1) * mm, (j < 2 ? -1 : 1) * mm};
                const int id = 500 + i * 4 + j;
                if (j == 0 && i % 10 == 0) {
                    side.put(id, {planar::Circle{at, 350'000}, 200'000, planar::Join::Spokes, 200'000, 4, 45});
                } else if (j < 2) {
                    side.put(id, {planar::Circle{at, 300'000}, 150'000});
                } else {
                    const Point d{350'000, 200'000};
                    side.put(id, {planar::Area::rectangle(at - d, at + d), 150'000});
                }
            }
            side.put(2500 + i, {planar::Line{centre + Point{-mm, -mm}, centre + Point{-mm, mm}, 75'000}, 150'000});
        }
    }

    Layers calculate(unsigned threads = 4) {
        Layers out;
        for (size_t i = 0; i < out.size(); ++i) out[i] = fills[i].calculate(threads);
        return out;
    }

    void moveVia() {
        for (auto& f : fills) f.put(0, hole(moved()));
    }

    static bool correct(const Layers& layers, bool changed) {
        for (const auto& layer : layers) {
            if (layer.empty() || !layer.contains({mm / 2, mm / 2}) || layer.contains(via(499)) ||
                layer.contains(via(0)) != changed || layer.contains(moved()) == changed) return false;
        }
        return true;
    }
};

} // namespace bl::bench
