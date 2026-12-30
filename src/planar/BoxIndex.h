#pragma once

#include "planar/Area.h"

#include <array>
#include <unordered_map>
#include <vector>

namespace bl::planar {

// Finds what lies at a place among hundreds of thousands of boxes, while they come, go and move.
// Boxes are known by small numbers of the caller's choice, from 0 up.
class BoxIndex {
public:
    void put(int key, const Bounds& box); // a second time: it has moved
    void remove(int key);
    void clear();

    const Bounds& box(int key) const { return m_entries[static_cast<std::size_t>(key)].box; } // of one that has been put
    std::vector<int> meeting(const Bounds& room) const; // all that share a point with it, by number

private:
    // Each box is in one square: that of its middle, in the finest grid whose squares are at least as large as the box.
    // So it reaches no further than half a square beyond its own.
    static constexpr int kFinest = 17; // squares of 2^17 nm, about 0.13 mm; each grid doubles them
    static constexpr int kGrids = 15;  // the last ones are larger than anything can be
    struct Entry {
        Bounds box;
        int grid = -1; // free
        std::uint64_t square = 0;
    };
    std::array<std::unordered_map<std::uint64_t, std::vector<int>>, kGrids> m_grids;
    std::vector<Entry> m_entries;
};

} // namespace bl::planar
