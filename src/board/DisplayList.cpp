#include "board/DisplayList.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace bl::board {
namespace {

using planar::Point;
using planar::kPerMm;

float mm(std::int64_t length) {
    return static_cast<float>(planar::toMm(length));
}

std::array<float, 4> anchor(Point p) {
    return {static_cast<float>(p.x / kPerMm), static_cast<float>(p.y / kPerMm),
            mm(p.x % kPerMm), mm(p.y % kPerMm)};
}

Instance triangle(Point a, Point b, Point c) {
    return {anchor(a), {mm(b.x - a.x), mm(b.y - a.y), mm(c.x - a.x), mm(c.y - a.y)},
            Instance::Triangle, 0, 0, 0};
}

} // namespace

Instance Instance::line(Point a, Point b, std::int64_t width) {
    if (width < 0) throw std::invalid_argument("Track width cannot be negative.");
    return {anchor(a), {mm(b.x - a.x), mm(b.y - a.y)}, Line, mm(width) / 2, 0, 0};
}

Instance Instance::disc(Point centre, std::int64_t diameter) {
    return line(centre, centre, diameter);
}

Instance Instance::box(Point centre, Point size, std::int64_t corner, double radians) {
    if (corner < 0 || size.x <= 0 || size.y <= 0 || corner > std::min(size.x, size.y) / 2) {
        throw std::invalid_argument("Check the pad size and corner radius.");
    }
    return {anchor(centre), {mm(size.x) / 2, mm(size.y) / 2}, Box, mm(corner), static_cast<float>(radians), 0};
}

Instance Instance::arc(Point centre, Point start, double radians, std::int64_t width) {
    if (start == centre || !std::isfinite(radians)) {
        throw std::invalid_argument("The arc needs a radius and a finite angle.");
    }
    Instance item = line(centre, start, width);
    item.shape = Arc;
    constexpr double turn = 2 * std::numbers::pi;
    item.turn = static_cast<float>(std::clamp(radians, -turn, turn));
    return item;
}

Instance Instance::nothing() { return triangle({}, {}, {}); }

void Edits::touch(size_t place) {
    constexpr size_t kMost = 1 << 17;
    if (m_places.size() >= kMost) { // the older half: whoever has not asked since gets everything
        m_places.erase(m_places.begin(), m_places.begin() + kMost / 2);
        m_first += kMost / 2;
    }
    m_places.push_back(static_cast<std::uint32_t>(place));
}

std::vector<Upload> Edits::since(Seen& seen, size_t size) const {
    std::vector<Upload> out;
    const size_t had = seen.edits < m_first ? 0 : std::min(seen.size, size);
    if (had) {
        std::vector<std::uint32_t> places(m_places.begin() + static_cast<std::ptrdiff_t>(seen.edits - m_first), m_places.end());
        std::sort(places.begin(), places.end());
        for (const size_t place : places) {
            if (place >= had) break;
            if (out.empty() || out.back().first + out.back().count < place) {
                out.push_back({place, 1});
            } else {
                out.back().count = place + 1 - out.back().first;
            }
        }
        constexpr size_t kManyCalls = 256; // more of them take longer than sending what lies between
        if (out.size() > kManyCalls) {
            out = {{out.front().first, out.back().first + out.back().count - out.front().first}};
        }
    }
    if (had < size) out.push_back({had, size - had});
    seen = {m_first + m_places.size(), size};
    return out;
}

size_t DisplayList::add(const Instance& item, int marks) {
    m_items.push_back(item);
    m_marks.push_back(static_cast<float>(marks));
    return m_items.size() - 1;
}

void DisplayList::replace(size_t index, const Instance& item) {
    m_items.at(index) = item;
    m_itemEdits.touch(index);
}

void DisplayList::mark(size_t index, int marks) {
    if (auto& now = m_marks.at(index); now != static_cast<float>(marks)) {
        now = static_cast<float>(marks);
        m_markEdits.touch(index);
    }
}

void DisplayList::clear() {
    m_items.clear();
    m_marks.clear();
    m_itemEdits.all();
    m_markEdits.all();
}

void DisplayList::fill(std::span<const std::vector<Point>> contours) {
    board::fill(m_items, contours);
    m_marks.resize(m_items.size());
}

void fill(std::vector<Instance>& out, std::span<const std::vector<Point>> contours) {
    // Between vertex heights the order of edges is fixed. Pair them at each
    // strip to leave holes empty. Only real boundaries get a hairline fringe.
    // A piece grows upwards for as long as the same two edges bound it: a copper
    // area of 10,000 corners is then some 20,000 triangles, not a row for each height.
    struct Edge {
        Point a, b;
        std::int64_t x(std::int64_t y) const {
            const double t = static_cast<double>(y - a.y) / (b.y - a.y);
            return a.x + std::llround(t * (b.x - a.x));
        }
    };
    std::vector<Edge> edges;
    std::vector<std::int64_t> heights;
    for (const auto& ring : contours) {
        if (ring.size() < 3) continue;
        Point a = ring.back();
        for (const auto b : ring) {
            if (a != b) out.push_back(Instance::line(a, b, 0));
            if (a.y != b.y) {
                edges.push_back(a.y < b.y ? Edge{a, b} : Edge{b, a});
                heights.push_back(a.y);
                heights.push_back(b.y);
            }
            a = b;
        }
    }
    std::sort(heights.begin(), heights.end());
    heights.erase(std::unique(heights.begin(), heights.end()), heights.end());
    std::sort(edges.begin(), edges.end(), [](auto& a, auto& b) { return a.a.y < b.a.y; });
    struct Cut {
        std::int64_t bottom, top;
        size_t edge;
        auto operator<=>(const Cut&) const = default;
    };
    using Sides = std::pair<size_t, size_t>; // the edges on the left and right of a piece
    std::map<Sides, std::int64_t> open, still; // where each piece begins
    const auto close = [&](const std::map<Sides, std::int64_t>& pieces, std::int64_t top) {
        for (const auto& [sides, y] : pieces) {
            const auto& left = edges[sides.first];
            const auto& right = edges[sides.second];
            const auto l = left.x(y), r = right.x(y), u = left.x(top), v = right.x(top);
            if (r > l) out.push_back(triangle({l, y}, {r, y}, {v, top}));
            if (v > u) out.push_back(triangle({l, y}, {v, top}, {u, top}));
        }
    };
    std::vector<size_t> active;
    std::vector<Cut> cuts;
    size_t next = 0;
    for (size_t i = 1; i < heights.size(); ++i) {
        const auto y = heights[i - 1], top = heights[i];
        std::erase_if(active, [&](size_t e) { return edges[e].b.y <= y; });
        while (next < edges.size() && edges[next].a.y <= y) active.push_back(next++);
        cuts.clear();
        for (const auto e : active) cuts.push_back({edges[e].x(y), edges[e].x(top), e});
        std::sort(cuts.begin(), cuts.end());
        still.clear();
        for (size_t j = 1; j < cuts.size(); j += 2) {
            const Sides sides{cuts[j - 1].edge, cuts[j].edge};
            const auto begun = open.extract(sides);
            still.emplace(sides, begun.empty() ? y : begun.mapped());
        }
        close(open, y);
        open.swap(still);
    }
    if (!heights.empty()) close(open, heights.back());
}

} // namespace bl::board
