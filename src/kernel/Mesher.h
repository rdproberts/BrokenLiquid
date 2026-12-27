#pragma once

#include <TopoDS_Shape.hxx>

namespace bl::kernel {

// Puts triangles on the faces of a shape that have none this fine: the library's own mesher, set up so
// that a flat face with a thousand holes takes a moment and little memory instead of seconds and
// gigabytes. No face is left without triangles (MeshMender.h). `angle` in radians.
void triangulate(const TopoDS_Shape& shape, double deflection, double angle, bool parallel = true);

// Has the presentations of the 3D view triangulate shapes in the same way.
void triangulateForDisplay();

} // namespace bl::kernel
