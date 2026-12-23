#pragma once

#include <TopoDS_Shape.hxx>

namespace bl::kernel {

// Puts triangles on the faces of a shape that have none this fine: the library's own mesher, set up so
// that a flat face with a thousand holes takes a moment and little memory instead of seconds and
// gigabytes. `angle` in radians.
void triangulate(const TopoDS_Shape& shape, double deflection, double angle, bool parallel = true);

// Closes the gaps no wider than `size` that the mesher left along the edges of a triangulated shape: where an outline
// makes a zigzag of a few thousandths, the triangles in it can be missing.
void closeSlivers(const TopoDS_Shape& shape, double size);

// Has the presentations of the 3D view triangulate shapes in the same way.
void triangulateForDisplay();

} // namespace bl::kernel
