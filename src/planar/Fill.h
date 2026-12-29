#pragma once

#include "planar/Neighbours.h"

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
    Fill(Area region, FillRules rules);
    void put(int key, const Obstacle& obstacle);
    void remove(int key);
    Area calculate(unsigned threads = 1);
    std::size_t tilesChanged() const { return m_changed; }

private:
    struct Mask {
        Area cut, connection;
        Bounds box;
    };
    struct Tile {
        Bounds box;
        Area edge;
        std::vector<Ring> inside;
        bool dirty = true;
    };

    Area m_centres;
    FillRules m_rules;
    Length m_radius;
    BoxIndex m_index, m_grid;
    std::unordered_map<int, Mask> m_masks;
    std::vector<Tile> m_tiles;
    std::size_t m_changed = 0;

    void mark(Bounds box);
    void pour(Tile& tile) const;
    Area islands(Area result) const;
};

Area fill(Area region, std::span<const Obstacle> obstacles, FillRules rules = {}, unsigned threads = 1);

} // namespace bl::planar
