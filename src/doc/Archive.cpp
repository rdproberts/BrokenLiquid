#include "doc/Archive.h"

#include "core/SafeFile.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <new>

namespace bl::doc {

namespace {

QString reason(const QFileDevice& file) { return file.errorString().trimmed(); }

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

std::optional<std::map<QString, QByteArray>> readArchive(const QString& path) {
    QZipReader zip(path);
    if (!zip.isReadable() || zip.status() != QZipReader::NoError) {
        return std::nullopt;
    }
    std::map<QString, QByteArray> out;
    for (const QZipReader::FileInfo& entry : zip.fileInfoList()) {
        if (entry.isFile) {
            out[entry.filePath] = zip.fileData(entry.filePath);
        }
    }
    if (zip.status() != QZipReader::NoError) {
        return std::nullopt;
    }
    return out;
}

QByteArray readArchiveEntry(const QString& path, const QString& name) {
    QZipReader zip(path);
    return zip.isReadable() ? zip.fileData(name) : QByteArray();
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
