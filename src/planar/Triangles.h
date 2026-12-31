#pragma once

#include "planar/Area.h"

#include <array>

namespace bl::planar {

// Triangles for drawing: corners in millimetres, and three numbers of corners for each.
struct Triangles {
    std::vector<std::array<float, 2>> corners;
    std::vector<std::uint32_t> triangles;

    void add(const Triangles& other);
};

// The area filled. It is cut into bands between the heights of its corners, and what goes on between the same two sides stays
// in one piece, so there are about as many triangles as corners. They overlap by a hair, so that nothing shines through.
void addTriangles(const Area& area, Triangles& out);
void addConvex(std::span<const Point> ring, Triangles& out); // quicker, for a shape without inward corners

} // namespace bl::planar
