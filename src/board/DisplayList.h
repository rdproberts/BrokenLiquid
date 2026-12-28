#pragma once

#include "planar/Point.h"

#include <array>
#include <cstdint>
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
    float shape, radius, turn, spare; // turn: of a box, or how far an arc goes; radians

    static Instance line(planar::Point a, planar::Point b, std::int64_t width);
    static Instance disc(planar::Point centre, std::int64_t diameter);
    static Instance box(planar::Point centre, planar::Point size, std::int64_t corner, double radians = 0);
    // Positive angles run anticlockwise. A whole turn draws a circle.
    static Instance arc(planar::Point centre, planar::Point start, double radians, std::int64_t width);
    static Instance nothing(); // keeps a place free
};

// Odd-even fill of simple contours, in either winding. Text uses the same path.
void fill(std::vector<Instance>& out, std::span<const std::vector<planar::Point>> contours);

struct Upload {
    size_t first, count;
    bool operator==(const Upload&) const = default;
};
struct Seen { // how far a copy on the card has come
    std::uint64_t edits = 0;
    size_t size = 0;
};

// Which places of a list changed. Any number of copies can follow it, each with a Seen of its own.
class Edits {
public:
    void touch(size_t place);
    void all() { m_first += m_places.size() + 1, m_places.clear(); }
    // What the copy has to be sent, in order and never twice; it has it from then on.
    std::vector<Upload> since(Seen& seen, size_t size) const;

private:
    std::uint64_t m_first = 1; // the number of the first edit kept. Copies that are older get everything
    std::vector<std::uint32_t> m_places;
};

class DisplayList {
public:
    size_t add(const Instance& item, int marks = 0);
    void replace(size_t index, const Instance& item);
    void fill(std::span<const std::vector<planar::Point>> contours);
    void clear();
    // Bits that say how an item is shown. They are sent apart from its shape.
    void mark(size_t index, int marks);

    const std::vector<Instance>& items() const { return m_items; }
    const std::vector<float>& marks() const { return m_marks; }
    std::vector<Upload> changedItems(Seen& seen) const { return m_itemEdits.since(seen, m_items.size()); }
    std::vector<Upload> changedMarks(Seen& seen) const { return m_markEdits.since(seen, m_marks.size()); }

private:
    std::vector<Instance> m_items;
    std::vector<float> m_marks;
    Edits m_itemEdits, m_markEdits;
};

using DisplayLayers = std::map<int, DisplayList>; // by the numbers their owner gives them

} // namespace bl::board
