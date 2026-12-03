#include "doc/Archive.h"

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

namespace bl::doc {

bool writeArchive(const QString& path, const ArchiveEntries& entries, QString* error) {
    auto fail = [error](const QString& text) {
        if (error) {
            *error = text;
        }
        return false;
    };
    const QString temp = path + QStringLiteral(".saving");
    {
        QZipWriter zip(temp);
        if (zip.status() != QZipWriter::NoError) {
            return fail(QObject::tr("Cannot write %1.").arg(temp));
        }
        zip.setCompressionPolicy(QZipWriter::AutoCompress);
        for (const auto& [name, bytes] : entries) {
            zip.addFile(name, bytes);
        }
        zip.close();
        if (zip.status() != QZipWriter::NoError) {
            QFile::remove(temp);
            return fail(QObject::tr("Writing %1 failed.").arg(temp));
        }
    }
    const QString backup = path + QStringLiteral(".bak");
    const bool replacing = QFileInfo::exists(path);
    if (replacing) {
        QFile::remove(backup);
        if (!QFile::rename(path, backup)) {
            QFile::remove(temp);
            return fail(QObject::tr("Cannot replace %1 (is it open elsewhere?).").arg(path));
        }
    }
    if (!QFile::rename(temp, path)) {
        if (replacing) {
            QFile::rename(backup, path); // put the previous version back
        }
        return fail(QObject::tr("Cannot move the saved file to %1; it is kept as %2.").arg(path, temp));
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

} // namespace bl::doc
