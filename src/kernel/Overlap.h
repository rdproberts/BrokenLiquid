#pragma once

#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>

#include <vector>

namespace bl::kernel {

// Whether a solid runs through itself or is folded inside out somewhere, or solids of one shape overlap.
// The library's validity check looks at each face and edge, and passes such bodies. Found on a mesh: a
// place inside a sound body is inside once, and no place less than not at all. Overlaps thinner than the
// mesh is fine (a five-hundredth of the size of the body) are not found; touching is no overlap.
bool overlapsItself(const TopoDS_Shape& shape);

// Whether sheets lie on each other somewhere or cross, other than along their free edges.
bool sheetsOverlap(const std::vector<TopoDS_Shape>& sheets);

// A chain that winds steadily round an axis: a helix, also a tapered one.
bool isHelix(const TopoDS_Wire& path);
// A chain with a corner in it, also where it closes.
bool hasCorner(const TopoDS_Wire& path);

} // namespace bl::kernel
