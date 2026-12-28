#include "board/read/Outline.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace bl::board::read {
namespace {

// Follow a horizontal ray. Offset it by a fraction of a grid cell so it
// never goes through an integer endpoint. The chord separates the two
// possible arcs through a pair of endpoints.
bool inside(Point p, const Loop& loop) {
    bool odd = false;
    for (const auto& edge : loop.edges) {
        const auto u = edge.end - edge.start, v = p - edge.start;
        const double x = double(v.x), y = double(v.y) + 0.125;
        if (!edge.mid) {
            if ((0 < y) != (u.y < y) && x < y * u.x / u.y) odd = !odd;
            continue;
        }
        const auto w = *edge.mid - edge.start;
        const double det = double(u.x) * w.y - double(u.y) * w.x;
        const double a = double(u.x) * u.x + double(u.y) * u.y;
        const double b = double(w.x) * w.x + double(w.y) * w.y;
        const double cx = (a * w.y - b * u.y) / (2 * det);
        const double cy = (b * u.x - a * w.x) / (2 * det);
        const double dx2 = cx * cx + y * (2 * cy - y);
        if (dx2 <= 0) continue;
        const double dx = std::sqrt(dx2);
        for (double hit : {cx - dx, cx + dx}) {
            if (hit > x && (u.x * y - u.y * hit) * det > 0) odd = !odd;
        }
    }
    return odd;
}

void validate(const Curve& edge) {
    if (edge.start == edge.end) throw Error(edge.where, "Outline edge has zero length.");
    if (edge.mid) {
        const auto u = edge.end - edge.start, v = *edge.mid - edge.start;
        if (double(u.x) * v.y == double(u.y) * v.x) {
            throw Error(edge.where, "An outline arc needs three different points off a straight line.");
        }
    }
}

} // namespace

std::vector<Loop> joinOutline(std::vector<Curve> edges, Length tolerance) {
    if (tolerance < 0 || tolerance > planar::kPerMm) throw Error({}, "Invalid outline tolerance.");
    const auto cell = [step = tolerance + 1](Point p) { return Point{p.x / step, p.y / step}; };
    const auto distance = [](Point a, Point b) { return std::hypot(double(a.x - b.x), double(a.y - b.y)); };
    std::map<Point, std::vector<size_t>> ends;
    for (size_t i = 0; i < edges.size(); ++i) {
        ends[cell(edges[i].start)].push_back(i);
        ends[cell(edges[i].end)].push_back(i);
    }

    std::vector<bool> used(edges.size());
    std::vector<Loop> loops;
    for (size_t i = 0; i < edges.size(); ++i) {
        if (used[i]) continue;
        auto& loop = loops.emplace_back();
        auto& path = loop.edges;
        path.push_back(std::move(edges[i]));
        used[i] = true;
        const auto first = path.front().start;
        for (;;) {
            const Point p = path.back().end;
            if (path.size() > 1 && distance(first, p) <= tolerance) {
                path.back().end = first;
                break;
            }
            double best = std::numeric_limits<double>::infinity();
            size_t which = edges.size();
            bool reverse = false;
            for (int x = -1; x <= 1; ++x) {
                for (int y = -1; y <= 1; ++y) {
                    const auto found = ends.find(cell(p) + Point{x, y});
                    if (found == ends.end()) continue;
                    for (auto j : found->second) {
                        if (used[j]) continue;
                        const auto a = distance(p, edges[j].start), b = distance(p, edges[j].end);
                        if (std::min(a, b) < best) {
                            best = std::min(a, b);
                            which = j;
                            reverse = b < a;
                        }
                    }
                }
            }
            if (best > tolerance) {
                throw Error(path.back().where, "Gap in the board outline near (" + std::to_string(p.x) +
                                                ", " + std::to_string(p.y) + ") nm.");
            }
            auto& next = edges[which];
            if (reverse) std::swap(next.start, next.end);
            next.start = p;
            used[which] = true;
            path.push_back(std::move(next));
        }
        for (const auto& edge : path) validate(edge);
    }
    for (auto& loop : loops) {
        for (const auto& outer : loops) {
            if (&outer != &loop && inside(loop.edges.front().start, outer)) loop.cutout = !loop.cutout;
        }
    }
    return loops;
}

} // namespace bl::board::read
