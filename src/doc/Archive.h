#pragma once

// The container of native files (ADR 0008): a ZIP archive of named entries. Parts (.blpart) and
// assemblies (.blasm) both use it; this is the only code that touches Qt's private zip classes.

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <exception>
#include <map>
#include <string>
#include <optional>
#include <vector>

namespace bl::doc {

inline constexpr const char* kThumbnailEntry = "thumb.png"; // a picture of what is in the file, for file lists
inline constexpr const char* kViewsEntry = "views.json";    // of a drawing: the lines of its views

using ArchiveEntries = std::vector<std::pair<QString, QByteArray>>;

// Writes the archive safely: the whole of it to <path>.saving, checked and flushed to the disk, which then
// takes the old file's place in one step; the old one becomes <path>.bak. Whatever goes wrong (a full
// disk, a locked file, a power cut), <path> has the old version or the new one, complete. False with
// `error` set when it is the old one.
bool writeArchive(const QString& path, const ArchiveEntries& entries, QString* error = nullptr);

// Writes `content` to `path` in the same safe way.
bool writeFileSafely(const QString& path, const QByteArray& content, QString* error = nullptr);

// Every file entry of the archive by name; nullopt if the file is not a readable ZIP archive, or what it holds is
// not what was written (a bad disk or copy): then `damaged` says so, for its user. A damaged entry that is only a
// copy of what the rest gives (the picture, stored results, the lines of views) is left out.
std::optional<std::map<QString, QByteArray>> readArchive(const QString& path, QString* damaged = nullptr,
                                                       qint64 byteLimit = -1);
QStringList archiveNames(const QString& path); // of its files, without unpacking them; empty if it is no ZIP archive
// One entry; empty if there is none or it is damaged. Quick also in a large archive.
QByteArray readArchiveEntry(const QString& path, const QString& name);

// Why a native file could not be read, for its user: damage the JSON library found in words (the
// library's own text goes to the log), the readers' own checks as they say it.
QString readProblem(const std::exception& e);
QString readProblem(const std::string& what); // e.what() of the exception, or a reader's own words

} // namespace bl::doc
