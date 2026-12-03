#pragma once

// Native assembly files (.blasm, PLAN.md 9.1): the same ZIP container as parts (ADR 0008) with
//   manifest.json   format, document type "assembly", schema version, app version
//   model.json      components (file references and placements), mates, units, properties
// Components refer to part files by a path relative to the assembly, the absolute path as a fallback
// and the part's file id (which finds a file that moved). The parts are not stored in the assembly.

#include "assembly/AssemblyModel.h"

#include <QByteArray>
#include <QString>

namespace bl::assembly {

inline constexpr int kAssemblySchema = 1; // bump with a migration in AssemblyFile.cpp when model.json changes
inline constexpr const char* kAssemblyExtension = "blasm";

// Writes safely (see doc::writeArchive).
// `thumbnail`: a small picture for file lists (PNG), if there is one.
bool saveAssembly(const AssemblyModel& model, const QString& path, QString* error = nullptr, const QByteArray& thumbnail = {});

struct LoadedAssembly {
    bool ok = false;
    QString error;
    AssemblyModel model; // not yet rebuilt: components have their files, not their parts
};
LoadedAssembly loadAssembly(const QString& path);

} // namespace bl::assembly
