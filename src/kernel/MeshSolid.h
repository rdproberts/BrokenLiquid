#pragma once

// Closed triangle meshes as bodies with true faces (PLAN.md 12.1, "closed meshes to solids"). Flat
// areas become planes; facets that bend gently into each other and whose corners all lie on one
// cylinder, cone or sphere become that surface; the rest keep their facets. The edges between true
// faces are where their surfaces meet, so the body can be filleted, measured and drawn like a
// modelled one.

#include <TopoDS_Shape.hxx>
#include <array>
#include <cstddef>
#include <gp_Pnt.hxx>
#include <vector>

namespace bl::kernel {

// Pieces with more triangles than this keep their facets (finding the surfaces takes too long).
constexpr std::size_t kMaxRecognisedTriangles = 120000;

// A closed shell of planes, cylinders, cones, spheres and leftover facets for one closed piece of a mesh:
// `triangles` (indices into `nodes`) hang together by their edges, each edge shared by two of them.
// Null when the piece is not closed, cannot be oriented, or its faces could not be joined into a
// valid body; the caller then keeps the facets.
TopoDS_Shape recognisedShell(const std::vector<gp_Pnt>& nodes,
                             const std::vector<std::array<int, 3>>& triangles);

} // namespace bl::kernel
