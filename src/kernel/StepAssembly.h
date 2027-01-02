#pragma once

// The assembly structure of STEP files (PLAN.md 9.2): which parts there are, which assemblies they make up
// and where each use of them sits; and every part placed on its own, for what has no assemblies in it.

#include "kernel/Export.h"
#include "kernel/Import.h"

#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class STEPCAFControl_Writer;

namespace bl::kernel {

struct StepPart {
    std::string name; // UTF-8; may be empty
    TopoDS_Shape shape;
    ShapeColors colors;
};

struct StepInstance {
    size_t part = 0;  // index into the parts
    std::string name; // of this use; may be empty
    gp_Trsf at;       // rotation and translation
};

// An assembly in the file: the parts and the assemblies it is made of.
struct StepGroup {
    struct Use {
        bool group = false; // of the assemblies, not of the parts
        size_t index = 0;
        std::string name;   // of this use; may be empty
        gp_Trsf at;         // in the assembly
    };
    std::string name; // UTF-8; may be empty
    std::vector<Use> uses;
};

struct StepAssembly {
    std::vector<StepPart> parts;
    std::vector<StepInstance> instances; // of the parts, in the whole
    std::vector<StepGroup> groups;       // each after those in it; the last is the whole
    bool structured = false; // the file says it is an assembly (not just bodies side by side)
};

// The structure of an imported file (its roots stand side by side at the origin).
StepAssembly assemblyOf(const ImportResult& imported);

// One part of an assembly to export: its bodies in its own coordinates.
struct ExportPart {
    std::string name;
    std::vector<ExportBody> bodies;
};

// Writes an assembly: STEP keeps its structure (each part once, placed by its components, and the assemblies
// of `groups`, if given); the other formats get every component's bodies in place.
ExportResult exportAssembly(const std::string& name, const std::vector<ExportPart>& parts,
                            const std::vector<StepInstance>& instances, const std::filesystem::path& file,
                            ExportFormat format, const ExportOptions& options = {}, const std::vector<StepGroup>& groups = {});

// Before writing, the kernel compares all corners of all openings of a face, to split those that two
// share. In a copper area with some hundred openings that takes minutes, so this asks for it only if
// one of the shapes has such a corner.
void splitCornersIfShared(STEPCAFControl_Writer& writer, const std::vector<TopoDS_Shape>& shapes);

} // namespace bl::kernel
