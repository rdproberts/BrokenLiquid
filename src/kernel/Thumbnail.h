#pragma once

// A small picture of shapes for file lists (PLAN.md 7.5), drawn without a graphics card: it is also
// made where there is no window.

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace bl::kernel {

struct ThumbnailItem {
    TopoDS_Shape shape;
    std::array<double, 3> color{0.72, 0.76, 0.81}; // sRGB, 0 to 1
    std::vector<std::pair<TopoDS_Face, std::array<double, 3>>> faces; // with a colour of their own
    gp_Trsf placement;
};

// The shapes from the isometric direction, filling a square of `size` pixels: RGBA, 4 bytes a pixel,
// transparent where there is nothing. Empty when there is nothing to draw. Uses the triangles the
// shapes have; faces without any are meshed in a copy.
std::vector<std::uint8_t> drawThumbnail(const std::vector<ThumbnailItem>& items, int size);

} // namespace bl::kernel
