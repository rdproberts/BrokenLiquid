#pragma once

// Native part files (.blpart, PLAN.md 9.1): a ZIP container with
//   manifest.json      format, document type, schema version, app version
//   model.json         features, sketches, body names/colours, units
//   shapes/<id>.brep   imported bodies (OCCT binary B-rep)
// The bodies themselves are rebuilt from the features on opening. Or the same as one JSON document,
// for version control (savePart's `plainText`).

#include "doc/PartModel.h"

#include <QByteArray>
#include <QString>

#include <nlohmann/json_fwd.hpp>

#include <map>
#include <optional>

namespace bl::doc {

inline constexpr int kPartSchema = 2; // bump with a migration in PartFile.cpp when model.json changes
inline constexpr const char* kPartExtension = "blpart";

// Writes safely: a temporary file first, then the old file becomes <name>.bak.
// `thumbnail`: a small picture for file lists (PNG), if there is one.
// `withBuild`: with what its features made when that took long to build (StoredBuild.h), so that it
// opens at once.
// `plainText` (PLAN.md 12.1): for version control, the same file as one JSON document instead of the
// ZIP container: the manifest's fields, "model" as model.json has it and "files" with the imported
// bodies as text B-rep, a line each. Its keys are sorted and it does not say when it was saved, so
// saving the same part again gives the same file and a change shows as the lines it changed. It has
// no thumbnail.
bool savePart(const PartModel& model, const QString& path, QString* error = nullptr, const QByteArray& thumbnail = {},
              bool plainText = false, bool withBuild = true);

// The entries of a part file in either form (a plain-text one as the ZIP entries it stands for), or
// of any other native file; nullopt if it is neither, or damaged.
std::optional<std::map<QString, QByteArray>> readPartEntries(const QString& path);

struct LoadedPart {
    bool ok = false;
    QString error;
    PartModel model;        // not yet rebuilt
    bool plainText = false; // the file is the plain-text form
};
LoadedPart loadPart(const QString& path);

// The plain-text form without a file, for what keeps sketches as a part does: the outline of a circuit board is in the
// board's file. partText() throws std::runtime_error with the reason.
nlohmann::json partText(const PartModel& model);
LoadedPart partFrom(const nlohmann::json& text);

} // namespace bl::doc
