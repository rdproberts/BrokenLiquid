#pragma once

// The assembly structure of STEP files (PLAN.md 9.2): which parts there are and where each use of
// them sits. Sub-assemblies are flattened: every part of them is placed on its own.

#include "kernel/Export.h"
#include "kernel/StepIO.h"

#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bl::kernel {

struct StepPart {
    std::string name; // UTF-8; may be empty
    TopoDS_Shape shape;
    std::optional<std::array<double, 3>> color; // sRGB, when the whole part has one
};

struct StepInstance {
    size_t part = 0;  // index into the parts
    std::string name; // of this use; may be empty
    gp_Trsf at;       // rotation and translation
};

struct StepAssembly {
    std::vector<StepPart> parts;
    std::vector<StepInstance> instances;
    bool structured = false; // the file says it is an assembly (not just bodies side by side)
};

// The structure of an imported file (its roots stand side by side at the origin).
StepAssembly assemblyOf(const ImportResult& imported);

// One part of an assembly to export: its bodies in its own coordinates.
struct ExportPart {
    std::string name;
    std::vector<ExportBody> bodies;
};

// Writes an assembly: STEP keeps its structure (each part once, placed by its components); mesh
// formats get every component's bodies in place.
ExportResult exportAssembly(const std::string& name, const std::vector<ExportPart>& parts,
                            const std::vector<StepInstance>& instances, const std::filesystem::path& file,
                            ExportFormat format, const ExportOptions& options = {});

} // namespace bl::kernel
