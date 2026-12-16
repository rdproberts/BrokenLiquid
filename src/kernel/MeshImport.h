#pragma once

// Reading triangle meshes (STL, OBJ, 3MF: what 3D printing uses) as bodies (Import.cpp). A closed mesh
// becomes a solid with its planes, cylinders, cones and spheres found again (MeshSolid.h), so that a
// box made of triangles is a box of six faces again and a drilled hole a hole; what lies on none of
// them keeps its facets, neighbouring triangles in one plane as one face.

#include "kernel/Import.h"

#include <gp_Pnt.hxx>

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bl::kernel {

struct MeshBody {
    std::string name; // UTF-8; may be empty
    std::vector<gp_Pnt> nodes;
    std::vector<std::array<int, 3>> triangles; // indices into nodes, counter-clockwise seen from outside
    std::optional<Rgb> color;
};

// More triangles than this make too many faces to model with: such a mesh is not read.
constexpr std::size_t kMaxMeshTriangles = 300000;

// The meshes of an STL (binary or ASCII), OBJ or 3MF file, in millimetres. Empty, with `error` set,
// when the file cannot be read.
std::vector<MeshBody> readMeshes(const std::filesystem::path& file, ImportFormat format, std::string& error);

// The faces of `mesh`, in shells of the triangles that hang together, with coplanar neighbours
// merged. Null when the mesh has no triangles.
TopoDS_Shape shapeOfMesh(const MeshBody& mesh);

} // namespace bl::kernel
