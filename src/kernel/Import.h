#pragma once

// Reading exchange formats (PLAN.md 9.2): STEP (AP203/AP214/AP242), IGES and the geometry kernel's
// own BREP, with names and colours where the format has them; and the meshes of 3D printing (STL, OBJ,
// 3MF) as bodies (MeshImport.h).

#include <TDF_Label.hxx>
#include <TDocStd_Document.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bl::kernel {

using Rgb = std::array<double, 3>; // sRGB, 0..1

// The colours of a shape: one for the most of it, and the faces that differ.
struct ShapeColors {
    std::optional<Rgb> all;
    std::vector<std::pair<TopoDS_Face, Rgb>> faces;

    bool empty() const { return !all && faces.empty(); }
};

// What an XCAF document says about the colours of the shape at `label`.
ShapeColors colorsAt(const TDF_Label& label);

struct ImportedRoot {
    TDF_Label label;    // XCAF label (keeps colours, names, assembly structure)
    std::string name;   // UTF-8; may be empty
    TopoDS_Shape shape;
    ShapeColors colors;
};

struct ImportResult {
    bool ok = false;
    std::string error;
    Handle(TDocStd_Document) doc;
    std::vector<ImportedRoot> roots;
    double seconds = 0.0;
};

enum class ImportFormat { Step, Iges, Brep, Stl, Obj, ThreeMf };

// The format for a file name's extension (case-insensitive): .step/.stp, .iges/.igs, .brep/.brp, .stl,
// .obj, .3mf.
std::optional<ImportFormat> importFormatFor(const std::filesystem::path& file);

// Reads a file of any of these formats into an XCAF document.
ImportResult importFile(const std::filesystem::path& file);

ImportResult importStep(const std::filesystem::path& file);
// Loose surfaces (most IGES files have nothing else) are sewn together, into solids where they close.
ImportResult importIges(const std::filesystem::path& file);
ImportResult importBrep(const std::filesystem::path& file); // text or binary
// A mesh format's triangles as bodies: solids where they close.
ImportResult importMesh(const std::filesystem::path& file, ImportFormat format);

// Writes a single shape as STEP (AP214). Returns false and fills `error` on failure.
bool exportStep(const TopoDS_Shape& shape, const std::filesystem::path& file, std::string* error = nullptr);

// UTF-8 helpers for OCCT string types and paths.
std::string toUtf8(const std::filesystem::path& p);

} // namespace bl::kernel
