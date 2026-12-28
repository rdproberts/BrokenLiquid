#pragma once

#include "planar/Area.h"

#include <algorithm>
#include <random>
#include <utility>

namespace bl::copper {

using planar::Area;
using planar::Length;
using planar::Point;
using planar::kPerMm;

// A square of copper round 2,000 obstacles: rectangles, or rectangles, round corners, discs and tracks in turn.
struct Pour {
    static constexpr Length size = 100 * kPerMm;
    Area board = Area::rectangle({0, 0}, {size, size});
    std::vector<Area> obstacles;
    std::vector<planar::Bounds> boxes;

    explicit Pour(bool mixed = false) {
        std::mt19937 random(16501);
        if (mixed) {
            const auto um = [&](unsigned from, unsigned to) -> Length { return 1000 * (from + random() % (to - from)); };
            for (int i = 0; i < 2000; ++i) {
                const Point p{um(2000, 98'000), um(2000, 98'000)}, half{um(150, 1000), um(150, 1000)};
                const Length radius = std::min(half.x, half.y);
                obstacles.push_back(i % 4 == 0   ? Area::rectangle(p - half, p + half)
                                    : i % 4 == 1 ? Area::rectangle(p - half, p + half, radius / 2)
                                    : i % 4 == 2 ? Area::circle(p, half.x)
                                                 : Area::track(p, p + Point{um(0, 1000), um(0, 1000)}, um(50, 250)));
            }
            return;
        }
        for (int i = 0; i < 2000; ++i) {
            const auto length = [&]() -> Length { return 300'000 + random() % 1'700'000; };
            const auto width = length(), height = length();
            const Point p{static_cast<Length>(random()) % (size - width),
                          static_cast<Length>(random()) % (size - height)};
            const Point q = p + Point{width, height};
            boxes.push_back({p, q});
            obstacles.push_back(Area::rectangle(p, q));
        }
    }

    Area fill() const { return board.subtract(obstacles); }

    // Independent integration, quadratic in the number of pads. Each column is
    // constant between adjacent x coordinates, so the blocked area is exact.
    Length reference() const {
        std::vector<Length> xs;
        for (const auto& b : boxes) {
            xs.push_back(b.low.x);
            xs.push_back(b.high.x);
        }
        std::sort(xs.begin(), xs.end());
        Length copper = size * size;
        std::vector<std::pair<Length, Length>> intervals;
        for (size_t i = 1; i < xs.size(); ++i) {
            intervals.clear();
            for (const auto& b : boxes) {
                if (b.low.x <= xs[i - 1] && b.high.x >= xs[i]) {
                    intervals.emplace_back(b.low.y, b.high.y);
                }
            }
            std::sort(intervals.begin(), intervals.end());
            Length top = 0;
            for (const auto& [lo, hi] : intervals) {
                if (hi > top) {
                    copper -= (xs[i] - xs[i - 1]) * (hi - std::max(lo, top));
                    top = hi;
                }
            }
        }
        return copper;
    }

    // The same for obstacles of any convex shape: the copper along 200,000 lines, 0.5 um apart. Level sides lie on
    // whole micrometres and the lines between them, so only the sloping sides add an error, and that of a sum of
    // straight pieces is far below what the trial allows.
    double lineSum() const {
        constexpr Length step = 500, lines = size / step;
        std::vector<std::vector<std::pair<double, double>>> blocked(lines);
        for (const Area& obstacle : obstacles) {
            const auto& ring = obstacle.rings().front();
            const auto box = obstacle.bounds();
            const Length first = box.low.y / step;
            std::vector<std::pair<double, double>> spans((box.high.y - box.low.y) / step + 2, {1e18, -1e18});
            for (size_t i = 0; i < ring.size(); ++i) {
                const Point a = std::min(ring[i], ring[(i + 1) % ring.size()], lower);
                const Point b = std::max(ring[i], ring[(i + 1) % ring.size()], lower);
                for (Length line = (a.y + step / 2 - 1) / step; line * step + step / 2 < b.y; ++line) {
                    const double x = a.x + double(line * step + step / 2 - a.y) / double(b.y - a.y) * double(b.x - a.x);
                    auto& [from, to] = spans[line - first];
                    from = std::min(from, x);
                    to = std::max(to, x);
                }
            }
            for (size_t i = 0; i < spans.size(); ++i) {
                if (spans[i].first <= spans[i].second) blocked[first + i].push_back(spans[i]);
            }
        }
        double copper = 0;
        for (auto& line : blocked) {
            std::sort(line.begin(), line.end());
            double free = double(size), end = 0;
            for (const auto& [from, to] : line) {
                free -= std::max(0.0, to - std::max(from, end));
                end = std::max(end, to);
            }
            copper += free * double(step);
        }
        return copper;
    }

private:
    static bool lower(Point a, Point b) { return a.y < b.y; }
};

inline std::vector<Area> tracks() {
    std::vector<Area> tracks;
    for (Length row = 0; row < 100; ++row) {
        for (Length col = 0; col < 100; ++col) {
            const Point p{col * kPerMm, row * kPerMm};
            tracks.push_back(Area::track(p, p + Point{kPerMm, 0}, 100'000));
        }
    }
    return tracks;
}

inline bool correctTracks(const Area& result) {
    const auto one = Area::track({}, {100 * kPerMm, 0}, 100'000);
    return result.rings().size() == 100 && result.area() == 100 * one.area();
}

} // namespace bl::copper
