#pragma once

// Assemblies in and out of exchange formats (PLAN.md 9.2): a STEP assembly becomes part files, a file for
// each assembly in it, and the assembly that places them.

#include "assembly/AssemblyModel.h"
#include "kernel/StepAssembly.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>

namespace bl::assembly {

struct ImportedAssembly {
    bool ok = false;
    QString error;
    AssemblyModel model; // not rebuilt; every component fixed where the file has it
    QStringList files;   // written: the parts, then the sub-assemblies
};

// Writes a file into `folder` for each part and each assembly inside `step` and places them. Files that are
// there already are never overwritten (a part gets another name).
ImportedAssembly importStepAssembly(const kernel::StepAssembly& step, const QString& sourceFile, const QString& folder,
                                    const Units& units);

// A folder for them beside the STEP file, named after it, that is not there yet.
QString importFolderFor(const QString& sourceFile);

// What to export of an assembly: the parts and where its visible components put them. `detached`: copies that share nothing with what is on screen
// (the mesh formats triangulate them). `exploded`: where the exploded view shown has them, in sub-assemblies too,
// instead of where the mates put them.
struct AssemblyExport {
    std::vector<kernel::ExportPart> parts;
    std::vector<kernel::StepInstance> instances;
    std::vector<kernel::StepGroup> groups; // its sub-assemblies, each after those in it; the last is the whole
};
// A design held as a single part can export as a group of named parts.
using PreparePart = std::function<std::optional<kernel::StepGroup>(const doc::PartModel&, std::vector<kernel::ExportPart>&)>;
AssemblyExport exportOf(const AssemblyModel& model, bool detached, bool exploded = false,
                        const PreparePart& prepare = {});

// The parts of an assembly, those in its sub-assemblies one by one.
struct PartCount {
    int shown = 0, hidden = 0, suppressed = 0;
};
PartCount countParts(const AssemblyModel& model);

// A small picture of the visible components (PNG), for the assembly's file.
QByteArray thumbnailOf(const AssemblyModel& model);

} // namespace bl::assembly
