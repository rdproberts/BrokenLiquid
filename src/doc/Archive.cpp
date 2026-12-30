#include "doc/Archive.h"

#include "core/CheckSum.h"
#include "core/SafeFile.h"
#include "doc/StoredBuild.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <algorithm>
#include <new>

namespace bl::doc {

namespace {

QString reason(const QFileDevice& file) { return file.errorString().trimmed(); }

bool asWritten(const QByteArray& bytes, const QZipReader::FileInfo& entry) {
    return bytes.size() == entry.size && crc32(bytes.constData(), static_cast<size_t>(bytes.size())) == entry.crc;
}

} // namespace

bool writeArchive(const QString& path, const ArchiveEntries& entries, QString* error) {
    auto fail = [error](const QString& text) {
        if (error) {
            *error = text;
        }
        return false;
    };
    const QString shown = QDir::toNativeSeparators(path);
    if (const QFileInfo info(path); info.exists() && !info.isWritable()) {
        return fail(QObject::tr("%1 is read-only.").arg(shown));
    }
    // In memory first: QZipWriter does not notice when its device refuses to take more.
    qint64 size = 0;
    for (const auto& [name, bytes] : entries) {
        size += bytes.size();
    }
    if (size > 4'000'000'000) {
        return fail(QObject::tr("%1 would be larger than a ZIP archive can be (4 GB).").arg(shown));
    }
    QByteArray archive;
    {
        QBuffer buffer(&archive);
        buffer.open(QIODevice::WriteOnly);
        QZipWriter zip(&buffer);
        zip.setCompressionPolicy(QZipWriter::AutoCompress);
        for (const auto& [name, bytes] : entries) {
            zip.addFile(name, bytes);
        }
        zip.close();
        if (zip.status() != QZipWriter::NoError) {
            return fail(QObject::tr("Packing %1 failed.").arg(shown));
        }
    }
    return writeFileSafely(path, archive, error);
}

bool writeFileSafely(const QString& path, const QByteArray& content, QString* error) {
    auto fail = [error](const QString& text) {
        if (error) {
            *error = text;
        }
        return false;
    };
    const QString shown = QDir::toNativeSeparators(path);
    if (const QFileInfo info(path); info.exists() && !info.isWritable()) {
        return fail(QObject::tr("%1 is read-only.").arg(shown));
    }
    const QString temp = path + QStringLiteral(".saving");
    QFile file(temp);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(QObject::tr("Cannot write %1.\n%2").arg(QDir::toNativeSeparators(temp), reason(file)));
    }
    const bool written = file.write(content) == content.size() && file.flush() && safefile::syncToDisk(file.handle());
    const QString why = reason(file);
    file.close();
    if (!written || file.error() != QFileDevice::NoError || QFileInfo(temp).size() != content.size()) {
        file.remove();
        return fail(QObject::tr("%1 could not be saved; its last version is unchanged. Is the disk full?\n%2").arg(shown, why));
    }
    std::string system;
    if (!safefile::replaceFile(temp.toStdWString(), path.toStdWString(), (path + QStringLiteral(".bak")).toStdWString(), system)) {
        file.remove();
        return fail(QObject::tr("Cannot replace %1 (is it open elsewhere?).\n%2").arg(shown, QString::fromStdString(system)));
    }
    return true;
}

std::optional<std::map<QString, QByteArray>> readArchive(const QString& path, QString* damaged, qint64 byteLimit) {
    QZipReader zip(path);
    if (!zip.isReadable() || zip.status() != QZipReader::NoError) {
        return std::nullopt;
    }
    std::map<QString, QByteArray> out;
    bool whole = true;
    for (const QZipReader::FileInfo& entry : zip.fileInfoList()) {
        if (!entry.isFile) {
            continue;
        }
        if (byteLimit >= 0) {
            if (entry.size < 0 || entry.size > byteLimit || out.size() >= 4096) {
                if (damaged) *damaged = QObject::tr("The archive is too large. Open individual files instead.");
                return std::nullopt;
            }
            byteLimit -= entry.size;
        }
        QByteArray bytes = zip.fileData(entry.filePath);
        const bool copy = entry.filePath == QLatin1String(kThumbnailEntry) || entry.filePath == QLatin1String(kViewsEntry);
        if (entry.filePath == QLatin1String(kBuiltEntry) || asWritten(bytes, entry)) { // stored results have a sum of their own
            out[entry.filePath] = std::move(bytes);
        } else if (!copy) {
            whole = false;
        }
    }
    if (!whole && damaged) {
        const QString name = QFileInfo(path).fileName();
        *damaged = QObject::tr("%1 could not be read: it is damaged (what it holds does not match its check sum).").arg(name);
        if (QFileInfo::exists(path + QStringLiteral(".bak"))) {
            *damaged += QLatin1Char(' ') + QObject::tr("Its version before the last save is still there as %1.bak.").arg(name);
        }
    }
    if (!whole || zip.status() != QZipReader::NoError) {
        return std::nullopt;
    }
    return out;
}

QStringList archiveNames(const QString& path) {
    QZipReader zip(path);
    QStringList names;
    if (zip.isReadable()) {
        for (const QZipReader::FileInfo& entry : zip.fileInfoList()) {
            if (entry.isFile) {
                names << entry.filePath;
            }
        }
    }
    return names;
}

QByteArray readArchiveEntry(const QString& path, const QString& name) {
    QZipReader zip(path);
    if (!zip.isReadable()) {
        return {};
    }
    const QList<QZipReader::FileInfo> entries = zip.fileInfoList();
    const auto entry = std::find_if(entries.begin(), entries.end(), [&name](const QZipReader::FileInfo& e) { return e.filePath == name; });
    const QByteArray bytes = entry == entries.end() ? QByteArray() : zip.fileData(name);
    return entry != entries.end() && asWritten(bytes, *entry) ? bytes : QByteArray();
}

QString readProblem(const std::exception& e) {
    if (dynamic_cast<const std::bad_alloc*>(&e)) {
        return QObject::tr("there is not enough memory");
    }
    return readProblem(std::string(e.what()));
}

QString readProblem(const std::string& what) {
    // The JSON library's texts all start so, e.g. "[json.exception.type_error.302] type must be ...".
    if (what.starts_with("[json.exception.parse_error")) {
        return QObject::tr("it is damaged (its text is cut off or changed)");
    }
    if (what.starts_with("[json.exception.")) {
        return QObject::tr("it is damaged (a value is missing or of the wrong kind)");
    }
    return QString::fromStdString(what);
}

} // namespace bl::doc
