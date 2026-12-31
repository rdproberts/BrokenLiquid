#include "planar/Triangles.h"

#include <algorithm>
#include <utility>

namespace bl::planar {
namespace {

struct Edge { // going up
    Point low, high;
    double slope = 0.0;

    Edge(Point a, Point b) : low(a), high(b), slope(static_cast<double>(b.x - a.x) / static_cast<double>(b.y - a.y)) {}
    double at(double y) const { return static_cast<double>(low.x) + slope * (y - static_cast<double>(low.y)); }
    bool operator==(const Edge&) const = default;
};
struct Active {
    Edge edge;
    double x = 0.0; // in the middle of the strip
};

struct Piece { // between two edges, from a height on
    Edge left, right;
    Length from = 0;
};

std::array<float, 2> inMm(double x, double y) { return {static_cast<float>(x / kPerMm), static_cast<float>(y / kPerMm)}; }

void add(const Piece& piece, Length to, Triangles& out) {
    constexpr double kHair = 200.0; // nm
    const auto corner = [](const Edge& e, Length y, double hair) { return inMm(e.at(static_cast<double>(y)), static_cast<double>(y) + hair); };
    const auto a = corner(piece.left, piece.from, -kHair), b = corner(piece.right, piece.from, -kHair);
    const auto c = corner(piece.right, to, kHair), d = corner(piece.left, to, kHair);
    const auto first = static_cast<std::uint32_t>(out.corners.size());
    out.corners.insert(out.corners.end(), {a, b, c, d});
    if (a != b) {
        out.triangles.insert(out.triangles.end(), {first, first + 1, first + 2});
    }
    if (c != d) {
        out.triangles.insert(out.triangles.end(), {first, first + 2, first + 3});
    }
}

} // namespace

void Triangles::add(const Triangles& other) {
    const auto first = static_cast<std::uint32_t>(corners.size());
    corners.insert(corners.end(), other.corners.begin(), other.corners.end());
    const std::size_t at = triangles.size(); // not reserve(): it would copy all of it for each of thousands of small ones
    triangles.resize(at + other.triangles.size());
    for (std::size_t i = 0; i < other.triangles.size(); ++i) {
        triangles[at + i] = first + other.triangles[i];
    }
}

void addConvex(std::span<const Point> ring, Triangles& out) {
    const auto first = static_cast<std::uint32_t>(out.corners.size());
    for (const Point p : ring) {
        out.corners.push_back(inMm(static_cast<double>(p.x), static_cast<double>(p.y)));
    }
    for (std::uint32_t i = 2; i < ring.size(); ++i) {
        out.triangles.insert(out.triangles.end(), {first, first + i - 1, first + i});
    }
}

void addTriangles(const Area& area, Triangles& out) {
    std::vector<Edge> edges;
    for (const Ring& ring : area.rings()) {
        for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const Point a = ring[j], b = ring[i];
            if (a.y != b.y) {
                edges.push_back(a.y < b.y ? Edge{a, b} : Edge{b, a});
            }
        }
    }
    std::ranges::sort(edges, {}, [](const Edge& e) { return std::pair(e.low.y, e.low.x); });
    std::vector<Length> heights;
    heights.reserve(2 * edges.size());
    for (const Edge& e : edges) {
        heights.push_back(e.low.y), heights.push_back(e.high.y);
    }
    std::ranges::sort(heights);
    heights.erase(std::ranges::unique(heights).begin(), heights.end());

    std::vector<Active> active; // from the left
    std::vector<Piece> open, now; // one for each two of them
    std::size_t next = 0;
    for (std::size_t h = 0; h < heights.size(); ++h) {
        const Length y = heights[h];
        std::erase_if(active, [y](const Active& a) { return a.edge.high.y == y; });
        for (; next < edges.size() && edges[next].low.y == y; ++next) {
            active.push_back({edges[next]});
        }
        // Corners are rounded to whole nanometres, so edges that touch may cross by one. In the middle of each strip it shows
        // which is on the left; the order from the start of an edge would put whole pieces on the wrong side.
        const double middle = h + 1 < heights.size() ? 0.5 * (static_cast<double>(y) + static_cast<double>(heights[h + 1])) : 0.0;
        for (Active& a : active) {
            a.x = a.edge.at(middle);
        }
        for (std::size_t i = 1; i < active.size(); ++i) { // nearly in order already
            if (active[i].x < active[i - 1].x) {
                const auto here = active.begin() + static_cast<std::ptrdiff_t>(i);
                const auto place = std::upper_bound(active.begin(), here, active[i].x, [](double x, const Active& a) { return x < a.x; });
                std::rotate(place, here, here + 1);
            }
        }
        now.clear();
        std::size_t was = 0;
        for (std::size_t i = 0; i + 1 < active.size(); i += 2) {
            const Edge &left = active[i].edge, &right = active[i + 1].edge;
            // Both lists go from left to right: what is passed over has ended.
            std::size_t same = was;
            while (same < open.size() && !(open[same].left == left && open[same].right == right)) {
                ++same;
            }
            if (same == open.size()) {
                now.push_back({left, right, y});
                continue;
            }
            for (; was < same; ++was) {
                add(open[was], y, out);
            }
            now.push_back(open[was++]);
        }
        for (; was < open.size(); ++was) {
            add(open[was], y, out);
        }
        std::swap(open, now);
    }
}

} // namespace bl::planar
