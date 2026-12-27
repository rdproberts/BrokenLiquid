#pragma once

#include <TopoDS_Shape.hxx>

namespace bl::kernel {

// What the library's mesher leaves undone. It gives up on some faces, mostly thin ones that end in a point, and on some
// curved ones it puts far too few triangles; a mesh then has holes, or runs beside the shape.

// Gives the faces of a triangulated shape that have no triangles their own: the outline as the faces beside them have it,
// filled, and refined until it follows the surface. `angle` in radians. How many it could not fill.
int fillUnmeshed(const TopoDS_Shape& shape, double deflection, double angle);

// That, and closes the gaps the mesher left along outlines and refines what strays from its surface by several times
// the deflection, for exports. How many faces have a mesh that still does not reach all of their outline.
int mendMesh(const TopoDS_Shape& shape, double deflection, double angle);

} // namespace bl::kernel
