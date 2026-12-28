#pragma once

#include "board/Layer.h"
#include "planar/Point.h"

#include <array>
#include <map>
#include <span>
#include <vector>

namespace bl::board {

// A disposable drawing cache. One instance expands into a quad on the card.
// Keeping the local dimensions separate preserves fine detail far from the origin.
struct Instance {
    enum Shape { Line, Box, Arc, Triangle };
    std::array<float, 4> origin; // whole and fractional millimetres
    std::array<float, 4> extent;
    float shape, radius, sweep, spare;

    static Instance line(planar::Point a, planar::Point b, std::int64_t width);
    static Instance disc(planar::Point centre, std::int64_t diameter);
    static Instance box(planar::Point centre, planar::Point size, std::int64_t corner);
    // Positive angles run anticlockwise. A whole turn draws a circle.
    static Instance arc(planar::Point centre, planar::Point start, double radians, std::int64_t width);
};

struct Upload {
    size_t first, count;
    bool operator==(const Upload&) const = default;
};

class DisplayList {
public:
    size_t add(Instance item);
    void replace(size_t index, Instance item);
    // Odd-even fill of simple contours, in either winding. Text uses the same path.
    void fill(std::span<const std::vector<planar::Point>> contours);

    const std::vector<Instance>& items() const { return m_items; }
    // A new buffer always receives the full list. Otherwise merge adjacent edits.
    std::vector<Upload> takeChanges(bool newBuffer = false);

private:
    std::vector<Instance> m_items;
    std::vector<size_t> m_changed;
    size_t m_sent = 0;
};

using DisplayLayers = std::map<Layer, DisplayList>;

} // namespace bl::board
