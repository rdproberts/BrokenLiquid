#pragma once

#include "planar/BoxIndex.h"

#include <limits>
#include <variant>

namespace bl::planar {

struct Line {
    Point start, end;
    Length halfWidth;
};
// As in Area::arcTrack the caps are at the given grid points. The sweep
// between their directions uses the whole nm radius of the anticlockwise start.
struct Arc {
    Point centre, start, end;
    bool clockwise;
    Length halfWidth;
};
struct Circle {
    Point centre;
    Length radius; // zero for a point query
};
using Shape = std::variant<Line, Arc, Circle, Area>;

Bounds bounds(const Shape& shape);

struct Distance {
    double nm = std::numeric_limits<double>::infinity();
    Point first, second; // on the two shapes, rounded only for display
};

// Test the returned gap itself against whole nm. Never measure between the rounded points.
Distance distance(const Shape& a, const Shape& b);

class Neighbours {
public:
    struct Hit {
        int key;
        Distance gap; // from the query to the stored shape
    };

    void put(int key, Shape shape); // use the same number to move it
    void remove(int key);
    const Shape& at(int key) const { return m_shapes.at(key); }
    // Those whose boxes are that near, by number: for a caller that knows which of them matter before it measures.
    std::vector<int> about(const Bounds& box, Length limit) const;
    std::vector<Hit> within(const Shape& shape, Length limit) const;
    std::vector<Hit> within(Bounds box, Length limit) const;

private:
    BoxIndex m_boxes;
    std::unordered_map<int, Shape> m_shapes;
};

} // namespace bl::planar
