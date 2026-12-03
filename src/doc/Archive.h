#pragma once

// The container of native files (ADR 0008): a ZIP archive of named entries. Parts (.blpart) and
// assemblies (.blasm) both use it; this is the only code that touches Qt's private zip classes.

#include <QByteArray>
#include <QString>

#include <map>
#include <optional>
#include <vector>

namespace bl::doc {

inline constexpr const char* kThumbnailEntry = "thumb.png"; // a picture of what is in the file, for file lists

using ArchiveEntries = std::vector<std::pair<QString, QByteArray>>;

// Writes the archive safely: to <path>.saving first, then the old file becomes <path>.bak and the
// new one is moved into place (the old one is put back if that fails). False with `error` set.
bool writeArchive(const QString& path, const ArchiveEntries& entries, QString* error = nullptr);

// Every file entry of the archive by name; nullopt if the file is not a readable ZIP archive.
std::optional<std::map<QString, QByteArray>> readArchive(const QString& path);
// One entry; empty if there is none. Quick also in a large archive.
QByteArray readArchiveEntry(const QString& path, const QString& name);

} // namespace bl::doc
