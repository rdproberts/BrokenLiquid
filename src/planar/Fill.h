#pragma once

#include "planar/Neighbours.h"

#include <atomic>

namespace bl::planar {

enum class Join { Separate, Solid, Spokes };
enum class Islands { Keep, Remove, BelowArea };

struct Obstacle {
    Shape shape;
    Length clearance;
    Join join = Join::Separate; // solid and spokes also mark connections to this net
    Length spokeWidth = 0; // at least FillRules::minWidth, half-width rounded out by at most one grid cell
    int count = 0;
    double degrees = 0; // first spoke, anticlockwise from +X
};

struct FillRules {
    Length minWidth = 0;
    Islands islands = Islands::Keep;
    double threshold = 0; // square nm, for BelowArea
};

// The area and the rules stay fixed. Replace an obstacle by number to move it.
// A refill only repours the affected tiles. Island membership is a board-wide decision.
class Fill {
public:
    struct Mask {
        Area cut, connection; // the first with corners where the tiles take their part of it
        Bounds box, cutBox;
    };

    Fill(Area region, FillRules rules);
    void put(int key, const Obstacle& obstacle) { put(key, maskOf(obstacle)); }
    void remove(int key);
    // The longer half of putting, for many threads at once.
    Mask maskOf(const Obstacle& obstacle) const;
    void put(int key, Mask mask);
    // Another thread may ask it to stop: then the result is empty, and what was not filled is still to be filled.
    Area calculate(unsigned threads = 1, const std::atomic_bool* stop = nullptr);
    // The same by hand, for those who fill several at once: so many parts can be done now, each in a thread of its own, and
    // then there may be more of them. When there are none, everything is in the result.
    std::size_t next();
    void part(std::size_t i);
    Area result() const;
    std::size_t tilesChanged() const { return m_changed; }

private:
    struct Tile {
        Bounds box, frame; // the frame is a little larger, and is what it looks at
        std::vector<int> of; // what it is joined from: up to four, which come before it
        int above = -1;      // the one it is joined into
        int level = 0;
        Area edge;
        std::vector<Ring> inside;
        bool dirty = true;
    };

    Area m_centres;
    FillRules m_rules;
    Length m_radius, m_step, m_beyond; // of the tiles and of their frames
    Point m_corner;                    // of the first tile
    BoxIndex m_index, m_grid;
    std::unordered_map<int, Mask> m_masks;
    std::vector<Tile> m_tiles; // the joined ones behind the others, and the last one is of everything
    std::vector<std::size_t> m_work;
    std::size_t m_changed = 0;

    int joined(int column, int columns, int row, int rows, int width);
    void mark(Bounds box);
    void fold(Area& area) const;
    void pour(Tile& tile) const;
    static void take(Tile& tile, Area copper);
    Area islands(Area result) const;
};

Area fill(Area region, std::span<const Obstacle> obstacles, FillRules rules = {}, unsigned threads = 1);

} // namespace bl::planar
