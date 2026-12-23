#pragma once

// Assemblies in and out of exchange formats (PLAN.md 9.2): a STEP assembly becomes part files and
// the assembly that places them.

#include "assembly/AssemblyModel.h"
#include "kernel/StepAssembly.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace bl::assembly {

struct ImportedAssembly {
    bool ok = false;
    QString error;
    AssemblyModel model; // not rebuilt; every component fixed where the file has it
    QStringList files;   // the part files written
};

// Writes a part file into `folder` for each part of `step` and places them. Files that are there
// already are never overwritten (a part gets another name). `name` is for parts without one.
ImportedAssembly importStepAssembly(const kernel::StepAssembly& step, const QString& sourceFile, const QString& folder,
                                    const Units& units);

// A folder for them beside the STEP file, named after it, that is not there yet.
QString importFolderFor(const QString& sourceFile);

// What to export of an assembly: the parts and where its visible components put them. `detached`: copies that share nothing with what is on screen
// (the mesh formats triangulate them).
struct AssemblyExport {
    std::vector<kernel::ExportPart> parts;
    std::vector<kernel::StepInstance> instances;
};
AssemblyExport exportOf(const AssemblyModel& model, bool detached);

// A small picture of the visible components (PNG), for the assembly's file.
QByteArray thumbnailOf(const AssemblyModel& model);

} // namespace bl::assembly
