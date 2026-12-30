#include "planar/Pieces.h"

#include "planar/Wide.h"

#include <algorithm>

namespace bl::planar {
namespace {

double signedSize(const Ring& ring) {
    detail::Wide sum;
    Point a = ring.back();
    for (const Point b : ring) {
        sum = sum + detail::product(a.x, b.y) - detail::product(a.y, b.x);
        a = b;
    }
    return sum.value() * 0.5;
}

// Differences within the board fit, and so do these products of them.
int side(Point a, Point b, Point p) {
    const Point v = b - a, u = p - a;
    const Length d = v.x * u.y - v.y * u.x;
    return (d > 0) - (d < 0);
}
bool isBetween(Point a, Point b, Point p) {
    return p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) && p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}
bool share(Point a, Point b, Point c, Point d) {
    const int one = side(a, b, c), two = side(a, b, d), three = side(c, d, a), four = side(c, d, b);
    return (one * two < 0 && three * four < 0) || (one == 0 && isBetween(a, b, c)) || (two == 0 && isBetween(a, b, d)) ||
           (three == 0 && isBetween(c, d, a)) || (four == 0 && isBetween(c, d, b));
}
Bounds boundsOf(Point a, Point b) {
    Bounds box;
    box.add(a);
    box.add(b);
    return box;
}
Bounds boundsOf(const Ring& ring) {
    Bounds box;
    for (const Point p : ring) box.add(p);
    return box;
}

} // namespace

Edges::Edges(std::span<const Ring> rings) {
    int number = 0;
    for (const Ring& ring : rings) {
        if (ring.size() > 1) {
            Point a = ring.back();
            for (const Point b : ring) {
                m_edges.push_back({a, b, number});
                a = b;
            }
        }
        ++number;
    }
    if (m_edges.empty()) {
        return;
    }
    m_low = m_high = m_edges.front().a.y;
    for (const Edge& e : m_edges) {
        m_low = std::min(m_low, e.b.y);
        m_high = std::max(m_high, e.b.y);
    }
    const std::size_t bands = std::clamp<std::size_t>(m_edges.size() / 32, 1, 4096);
    m_height = (m_high - m_low) / static_cast<Length>(bands) + 1;
    m_starts.assign(bands + 1, 0);
    const auto each = [&](auto&& f) {
        for (std::size_t i = 0; i < m_edges.size(); ++i) {
            const auto [low, high] = std::minmax(m_edges[i].a.y, m_edges[i].b.y);
            for (std::size_t band = bandOf(low), last = bandOf(high); band <= last; ++band) f(band, i);
        }
    };
    each([&](std::size_t band, std::size_t) { ++m_starts[band + 1]; });
    for (std::size_t i = 1; i < m_starts.size(); ++i) m_starts[i] += m_starts[i - 1];
    m_order.resize(m_starts.back());
    std::vector<std::size_t> next(m_starts.begin(), m_starts.end() - 1);
    each([&](std::size_t band, std::size_t i) { m_order[next[band]++] = i; });
}

Pieces::Pieces(Area area) : m_area(std::move(area)), m_edges(m_area.rings()) {
    const auto& rings = m_area.rings();
    m_pieceOf.assign(rings.size(), -1);
    std::vector<int> holes;
    for (int i = 0; i < static_cast<int>(rings.size()); ++i) {
        const Ring& ring = rings[static_cast<std::size_t>(i)];
        if (const double size = signedSize(ring); size > 0.0) {
            m_pieceOf[static_cast<std::size_t>(i)] = static_cast<int>(m_pieces.size());
            m_boxes.put(static_cast<int>(m_pieces.size()), boundsOf(ring));
            m_pieces.push_back({{i}, size});
            m_outer.push_back(size);
        } else {
            holes.push_back(i);
        }
    }
    for (const int i : holes) {
        // No other ring runs through the middle of an edge, so there the answer is plain. The hole is one of the smallest
        // ring round it, even where that one lies in a hole of another piece.
        const Ring& hole = rings[static_cast<std::size_t>(i)];
        int owner = -1;
        for (const int ring : round(hole[0] + hole[1])) {
            const int piece = m_pieceOf[static_cast<std::size_t>(ring)];
            if (isOuter(ring) && (owner < 0 || m_outer[static_cast<std::size_t>(piece)] < m_outer[static_cast<std::size_t>(owner)])) owner = piece;
        }
        if (owner >= 0) {
            m_pieces[static_cast<std::size_t>(owner)].rings.push_back(i);
            m_pieces[static_cast<std::size_t>(owner)].size += signedSize(hole);
            m_pieceOf[static_cast<std::size_t>(i)] = owner;
        }
    }
}

std::vector<int> Pieces::round(Point twice) const {
    const Length y = twice.y >= 0 ? twice.y / 2 : -((1 - twice.y) / 2); // downwards
    std::vector<int> crossed;
    m_edges.near({{-kLimit, y}, {twice.x / 2 + 1, y + 1}}, [&](const Edges::Edge& e) {
        const Point a{2 * e.a.x, 2 * e.a.y}, b{2 * e.b.x, 2 * e.b.y};
        if ((a.y > twice.y) == (b.y > twice.y)) {
            return;
        }
        const Point low = a.y < b.y ? a : b, high = a.y < b.y ? b : a;
        // The edge is to the left of the place.
        if ((detail::product(high.x - low.x, twice.y - low.y) - detail::product(twice.x - low.x, high.y - low.y)).sign() < 0) {
            crossed.push_back(e.ring);
        }
    });
    std::ranges::sort(crossed);
    std::vector<int> odd;
    for (std::size_t i = 0; i < crossed.size();) {
        std::size_t next = i;
        while (next < crossed.size() && crossed[next] == crossed[i]) ++next;
        if ((next - i) % 2 == 1) odd.push_back(crossed[i]);
        i = next;
    }
    return odd;
}

bool Pieces::isOuter(int ring) const {
    const int piece = m_pieceOf[static_cast<std::size_t>(ring)];
    return piece >= 0 && m_pieces[static_cast<std::size_t>(piece)].rings.front() == ring;
}

// It lies in a piece when it is inside the smallest outer ring round it, and in no hole of that.
int Pieces::at(Point p) const {
    const std::vector<int> rings = round(p + p);
    int in = -1;
    for (const int ring : rings) {
        const int piece = m_pieceOf[static_cast<std::size_t>(ring)];
        if (isOuter(ring) && (in < 0 || m_outer[static_cast<std::size_t>(piece)] < m_outer[static_cast<std::size_t>(in)])) in = piece;
    }
    return std::ranges::count_if(rings, [&](int ring) { return m_pieceOf[static_cast<std::size_t>(ring)] == in; }) == 1 ? in : -1;
}

std::vector<int> Pieces::touching(const Area& other) const {
    std::vector<int> found;
    const auto once = [&found] {
        std::ranges::sort(found);
        found.erase(std::ranges::unique(found).begin(), found.end());
    };
    for (const Ring& ring : other.rings()) {
        Point a = ring.back();
        for (const Point b : ring) {
            // The box round a long slanting edge holds much that is far from the edge. So it goes in steps of a millimetre.
            const Point way = b - a;
            const Length steps = std::min(std::abs(way.x), std::abs(way.y)) / kPerMm + 1;
            Point from = a;
            for (Length i = 1; i <= steps; ++i) {
                const Point to = a + Point{way.x * i / steps, way.y * i / steps};
                Bounds box = boundsOf(from, to);
                box = {box.low - Point{1, 1}, box.high + Point{1, 1}};
                m_edges.near(box, [&](const Edges::Edge& e) {
                    if (const int piece = m_pieceOf[static_cast<std::size_t>(e.ring)]; piece >= 0 && share(a, b, e.a, e.b)) found.push_back(piece);
                });
                from = to;
            }
            a = b;
        }
        if (const int in = at(ring.front()); in >= 0) found.push_back(in);
    }
    once();
    // And small pieces may lie inside of it.
    const Bounds box = other.bounds();
    const std::size_t count = found.size();
    for (const int piece : m_boxes.meeting(box)) {
        const Ring& ring = m_area.rings()[static_cast<std::size_t>(m_pieces[static_cast<std::size_t>(piece)].rings.front())];
        if (box.contains(ring.front()) && !std::binary_search(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(count), piece) &&
            other.contains(ring.front())) {
            found.push_back(piece);
        }
    }
    once();
    return found;
}

bool Pieces::isTouching(int piece, const Area& other) const {
    const Bounds room = other.bounds();
    const Pieces::Piece& one = m_pieces[static_cast<std::size_t>(piece)];
    const auto each = [](const Ring& ring, auto&& f) {
        Point a = ring.back();
        for (const Point b : ring) {
            f(a, b);
            a = b;
        }
    };
    const auto isNear = [](Point a, Point b, const Bounds& box) {
        return std::min(a.x, b.x) <= box.high.x && std::max(a.x, b.x) >= box.low.x && std::min(a.y, b.y) <= box.high.y && std::max(a.y, b.y) >= box.low.y;
    };
    std::vector<std::pair<Point, Point>> near;
    for (const int number : one.rings) {
        each(m_area.rings()[static_cast<std::size_t>(number)], [&](Point a, Point b) {
            if (isNear(a, b, room)) near.emplace_back(a, b);
        });
    }
    bool found = false;
    for (std::size_t i = 0; i < other.rings().size() && !found && !near.empty(); ++i) {
        each(other.rings()[i], [&](Point a, Point b) {
            const Bounds side = boundsOf(a, b);
            found = found || std::ranges::any_of(near, [&](const auto& e) { return isNear(e.first, e.second, side) && share(a, b, e.first, e.second); });
        });
    }
    if (found) return true;
    // Their borders stay apart, so one lies in the other or they have nothing in common.
    for (const Ring& ring : other.rings()) {
        const Point p = ring.front();
        bool isInside = false;
        for (const int number : one.rings) {
            each(m_area.rings()[static_cast<std::size_t>(number)], [&](Point a, Point b) {
                if ((a.y > p.y) == (b.y > p.y)) return;
                const Point low = a.y < b.y ? a : b, high = a.y < b.y ? b : a;
                if ((high.x - low.x) * (p.y - low.y) < (p.x - low.x) * (high.y - low.y)) isInside = !isInside; // it is to the left
            });
        }
        if (isInside) return true;
    }
    const Point first = m_area.rings()[static_cast<std::size_t>(one.rings.front())].front();
    return room.contains(first) && other.contains(first);
}

Area Pieces::only(const std::vector<char>& kept) const {
    Area out;
    for (std::size_t i = 0; i < m_pieceOf.size(); ++i) { // in their order, which is that of an area
        if (m_pieceOf[i] >= 0 && kept[static_cast<std::size_t>(m_pieceOf[i])]) out.m_rings.push_back(m_area.m_rings[i]);
    }
    return out;
}

} // namespace bl::planar
