#pragma once

// Exporting bodies to exchange formats (PLAN.md 9.2):
//   STEP  exact B-rep, with the names of bodies and the colours of bodies and faces (AP214)
//   IGES  exact surfaces (trimmed, entity 144: what every reader knows), with names and colours
//   BREP  the geometry kernel's own text format: shapes only
//   STL   triangle mesh, binary or ASCII, millimetres
//   OBJ   triangle mesh with a .mtl file for colours, millimetres
//   GLB   binary glTF 2.0: one mesh and material per body, metres, Y up (as the format requires)
//   3MF   for 3D printing: one closed mesh per body (vertices shared, as slicers want), with its
//         name and colour, millimetres
// GLB and 3MF hold a shape that is there several times once, with its places.

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class Bnd_Box;

namespace bl::kernel {

enum class ExportFormat { Step, Iges, Brep, Stl, Obj, Glb, ThreeMf };

// The format for a file name's extension (case-insensitive): .step/.stp, .iges/.igs, .brep/.brp, .stl,
// .obj, .glb, .3mf.
std::optional<ExportFormat> exportFormatFor(const std::filesystem::path& file);
// What ExportOptions::atOrigin moves things by, given the box round them.
std::array<double, 3> toOrigin(const Bnd_Box& box);
// The usual extension without the dot ("step", "iges", "stl", ...).
const char* exportExtension(ExportFormat format);
bool isMeshFormat(ExportFormat format);

enum class MeshQuality { Coarse, Normal, Fine };

struct ExportBody {
    std::string name;                                // UTF-8
    TopoDS_Shape shape;
    std::array<double, 3> color{0.72, 0.76, 0.81};   // sRGB, 0..1
    std::vector<std::pair<TopoDS_Face, std::array<double, 3>>> faces{}; // of another colour (STEP and IGES)
    std::string part{}; // whose copy this is, where `name` is the copy's own; may be empty
};

struct ExportOptions {
    MeshQuality quality = MeshQuality::Normal;
    double tolerance = 0.0; // mm between a mesh and the shape at the most; 0: as the quality has it
    bool stlAscii = false;
    bool atOrigin = false; // everything moved together so that its middle is at the origin (ExportResult::moved)
};

struct ExportResult {
    bool ok = false;
    std::string error;
    std::string warning;       // written, but not as it should be
    std::size_t triangles = 0; // mesh formats
    std::size_t bodies = 0;    // written, each place of a shape counted
    std::size_t shapes = 0;    // different ones among them
    std::array<double, 3> moved{0.0, 0.0, 0.0}; // atOrigin: by how much, in whole mm; back by the opposite
    double seconds = 0.0;
};

// Writes `bodies` to `file`. Mesh formats triangulate the shapes in place: pass shapes from
// detachedCopy() when the originals are on screen and this runs on a worker thread.
ExportResult exportBodies(const std::vector<ExportBody>& bodies, const std::filesystem::path& file,
                          ExportFormat format, const ExportOptions& options = {});

// Calls `write`, which sets `result`, with a path beside `file`, and puts what it wrote in the place of
// `file` only if that went well (core/SafeFile.h).
void writeExport(const std::filesystem::path& file, ExportResult& result,
                 const std::function<void(const std::filesystem::path&)>& write);

// A copy of `shape` that shares no topology or mesh with it.
TopoDS_Shape detachedCopy(const TopoDS_Shape& shape);

// Mesh tolerances for `shape` at `quality`: the chord error scales with the shape's size.
struct MeshTolerance {
    double linear = 0.1;  // model units (mm)
    double angular = 0.5; // radians
};
MeshTolerance meshTolerance(const TopoDS_Shape& shape, MeshQuality quality);
MeshTolerance meshTolerance(const TopoDS_Shape& shape, const ExportOptions& options);
// The least ExportOptions::tolerance for `shape`: a finer one takes gigabytes. Exports refuse less.
double finestTolerance(const TopoDS_Shape& shape);

} // namespace bl::kernel
