#pragma once

#include "planar/BoxIndex.h"

namespace bl::planar {

// The edges of many rings by their height, so that a question about one place looks at those beside it only.
class Edges {
public:
    struct Edge {
        Point a, b;
        int ring; // by its number
    };

    Edges() = default;
    explicit Edges(std::span<const Ring> rings);

    // Calls f(edge) once for each whose own box shares a point with this one.
    template <class F> void near(const Bounds& box, F&& f) const {
        if (m_edges.empty() || box.empty() || box.high.y < m_low || box.low.y > m_high) {
            return;
        }
        const std::size_t first = bandOf(box.low.y), last = bandOf(box.high.y);
        for (std::size_t band = first; band <= last; ++band) {
            for (std::size_t i = m_starts[band]; i < m_starts[band + 1]; ++i) {
                const Edge& e = m_edges[m_order[i]];
                const Length low = e.a.y < e.b.y ? e.a.y : e.b.y, high = e.a.y < e.b.y ? e.b.y : e.a.y;
                if (low <= box.high.y && high >= box.low.y && (e.a.x < e.b.x ? e.a.x : e.b.x) <= box.high.x &&
                    (e.a.x < e.b.x ? e.b.x : e.a.x) >= box.low.x && (band == first || bandOf(low) == band)) {
                    f(e);
                }
            }
        }
    }

private:
    std::size_t bandOf(Length y) const {
        return y <= m_low ? 0 : y >= m_high ? m_starts.size() - 2 : static_cast<std::size_t>((y - m_low) / m_height);
    }

    std::vector<Edge> m_edges;
    Length m_low = 0, m_high = 0, m_height = 1;
    std::vector<std::size_t> m_starts, m_order; // of each band its edges, one band after the other
};

// The connected pieces of an area: outer rings, each with the holes in it. Made once, it answers quickly even where a
// piece has thousands of holes.
class Pieces {
public:
    struct Piece {
        std::vector<int> rings; // numbers in the area; the outer one first
        double size = 0.0;      // square nm, without the holes
    };

    Pieces() = default;
    explicit Pieces(Area area);

    const Area& area() const { return m_area; }
    const std::vector<Piece>& all() const { return m_pieces; } // in the order of their outer rings
    Area only(const std::vector<char>& kept) const;            // of the pieces with a yes
    int at(Point p) const; // the one it lies in, by number; -1: in none. On the very edge it may say either
    // Which of them share at least a point with it, by number.
    std::vector<int> touching(const Area& other) const;
    // The same about one of them: quicker where that is small, and slower where it is large.
    bool isTouching(int piece, const Area& other) const;

private:
    Area m_area;
    Edges m_edges;
    std::vector<Piece> m_pieces;
    BoxIndex m_boxes; // of the pieces
    std::vector<int> m_pieceOf; // of each ring
    std::vector<double> m_outer; // of each piece, the size with its holes

    bool isOuter(int ring) const;
    std::vector<int> round(Point twice) const; // the rings round a place, given in half nanometres
};

} // namespace bl::planar
