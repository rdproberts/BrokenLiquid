#include "drawing/Package.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "doc/Archive.h"
#include "drawing/DrawingDocument.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QTemporaryDir>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <functional>
#include <set>

namespace bl::drawing {
namespace {

using nlohmann::json;

QString clean(const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); }
QString keyOf(const QString& path) { // the same for the same file
#ifdef _WIN32
    return clean(path).toLower();
#else
    return clean(path);
#endif
}
bool isAssembly(const QString& path) { return path.endsWith(QLatin1String(".blasm"), Qt::CaseInsensitive); }

bool isBelow(const QString& path, const QString& folder) {
    return !folder.isEmpty() && keyOf(path).startsWith(keyOf(folder) + (folder.endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")));
}

class Collector {
public:
    explicit Collector(QString folder) : m_folder(std::move(folder)) {}

    void add(const QString& file, const QString& user, const QString& instead, const assembly::AssemblyModel* inside) {
        if (file.isEmpty()) {
            return;
        }
        const QString key = keyOf(file);
        const auto known = m_places.find(key);
        const bool first = known == m_places.end();
        const size_t at = first ? m_files.size() : known.value();
        if (first) {
            m_places.insert(key, at);
            UsedFile f;
            f.path = clean(file);
            f.missing = !QFileInfo::exists(f.path);
            f.outside = !m_folder.isEmpty() && !isBelow(f.path, m_folder);
            m_files.push_back(std::move(f));
        }
        UsedFile& f = m_files[at];
        ++f.times;
        if (!f.usedBy.contains(user)) {
            f.usedBy << user;
        }
        if (f.instead.isEmpty()) {
            f.instead = instead;
        }
        if (first && isAssembly(file)) { // what it uses in turn
            if (inside) {
                of(*inside, QFileInfo(file).fileName());
            } else if (!f.missing) {
                of(assembly::loadAssembly(file).model, QFileInfo(file).fileName());
            }
        }
    }
    void of(const assembly::AssemblyModel& model, const QString& user) {
        for (const assembly::Component& c : model.components) {
            if (!c.isCopy()) {
                add(c.file, user, c.instead, c.assembly.get());
            }
        }
    }
    std::vector<UsedFile> take() { return std::move(m_files); }

private:
    QString m_folder;
    QMap<QString, size_t> m_places;
    std::vector<UsedFile> m_files;
};

// The file names in `j`, wherever they are, as the readers find them: `placed` gives the new place of one.
bool relink(json& j, const QDir& from, const QDir& to, const std::function<QString(const QString&)>& placed) {
    bool changed = false;
    if (j.is_object() && j.contains("file") && j.contains("absolute") && j["file"].is_string() && j["absolute"].is_string()) {
        const QString relative = QDir::cleanPath(from.absoluteFilePath(QString::fromStdString(j["file"].get<std::string>())));
        const QString absolute = QString::fromStdString(j["absolute"].get<std::string>());
        const QString used = !absolute.isEmpty() && !QFileInfo::exists(relative) && QFileInfo::exists(absolute) ? absolute : relative;
        if (const QString place = placed(used); !place.isEmpty()) {
            j["file"] = to.relativeFilePath(place).toStdString();
            j["absolute"] = place.toStdString();
            changed = true;
        }
    }
    if (j.is_structured()) {
        for (json& inner : j) {
            changed |= relink(inner, from, to, placed);
        }
    }
    return changed;
}

} // namespace

std::vector<UsedFile> usedFiles(const doc::DocumentBase& document) {
    Collector all(document.filePath().isEmpty() ? QString() : QFileInfo(document.filePath()).absolutePath());
    if (const auto* a = qobject_cast<const assembly::AssemblyDocument*>(&document)) {
        all.of(a->model(), document.title());
    } else if (const auto* d = qobject_cast<const DrawingDocument*>(&document)) {
        for (const Sheet& sheet : d->model().sheets) {
            for (const View& view : sheet.views) {
                if (view.kind == ViewKind::Model) {
                    all.add(view.file, document.title(), view.instead, nullptr);
                }
            }
        }
    }
    return all.take();
}

QString package(const doc::DocumentBase& document, const QString& target, QString* error) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("bl::drawing::Package", text); };
    const auto fail = [error](const QString& why) {
        if (error) {
            *error = why;
        }
        return QString();
    };
    const QString source = document.filePath().isEmpty() ? QString() : clean(document.filePath());
    if (source.isEmpty() || !QFileInfo::exists(source) || document.isModified()) {
        return fail(tr("Save %1 first: the copy is made of the files.").arg(document.title()));
    }
    const std::vector<UsedFile> files = usedFiles(document);
    QStringList missing;
    for (const UsedFile& f : files) {
        if (f.missing) {
            missing << QDir::toNativeSeparators(f.path);
        }
    }
    if (!missing.isEmpty()) {
        return fail(tr("These files are not there: %1").arg(missing.join(QStringLiteral(", "))));
    }
    const bool zipped = target.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive);
    const QString folder = zipped ? QString() : clean(target);
    if (!zipped && QFileInfo::exists(folder) && (!QFileInfo(folder).isDir() || !QDir(folder).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot))) {
        return fail(tr("%1 is not empty: choose a new folder.").arg(QDir::toNativeSeparators(folder)));
    }
    // Where each goes, relative to the copy.
    const QDir home = QFileInfo(source).absoluteDir();
    QMap<QString, QString> placeOf{{keyOf(source), QFileInfo(source).fileName()}};
    std::set<QString> taken{QFileInfo(source).fileName().toLower()};
    for (const UsedFile& f : files) {
        QString place = f.outside ? QStringLiteral("Other Files/") + QFileInfo(f.path).fileName() : home.relativeFilePath(f.path);
        for (int n = 2; !taken.insert(place.toLower()).second && !placeOf.contains(keyOf(f.path)); ++n) {
            const QFileInfo info(f.path);
            place = QStringLiteral("Other Files/%1 (%2).%3").arg(info.completeBaseName()).arg(n).arg(info.suffix());
        }
        if (!placeOf.contains(keyOf(f.path))) {
            placeOf.insert(keyOf(f.path), place);
        }
    }
    // In a zip archive nothing knows its absolute place; the readers go by the relative one.
    const QDir root(zipped ? home.absoluteFilePath(QFileInfo(target).completeBaseName()) : folder);
    doc::ArchiveEntries written;
    QStringList sources{source};
    for (const UsedFile& f : files) {
        sources << f.path;
    }
    for (const QString& path : std::as_const(sources)) {
        const QString place = placeOf.value(keyOf(path));
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return fail(tr("%1 could not be read: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
        }
        QByteArray content = file.readAll();
        file.close();
        if (isAssembly(path) || path.endsWith(QLatin1String(".bldraw"), Qt::CaseInsensitive)) {
            QString damaged;
            const auto archive = doc::readArchive(path, &damaged);
            if (!archive) {
                return fail(damaged.isEmpty() ? tr("%1 could not be read.").arg(QDir::toNativeSeparators(path)) : damaged);
            }
            doc::ArchiveEntries entries;
            for (const auto& [name, bytes] : *archive) {
                QByteArray data = bytes;
                if (name == QLatin1String("model.json")) {
                    json model = json::parse(bytes.constBegin(), bytes.constEnd(), nullptr, false);
                    if (model.is_discarded()) {
                        return fail(tr("%1 could not be read.").arg(QDir::toNativeSeparators(path)));
                    }
                    relink(model, QFileInfo(path).absoluteDir(), QFileInfo(root.absoluteFilePath(place)).absoluteDir(), [&](const QString& used) {
                        const auto at = placeOf.constFind(keyOf(used));
                        return at == placeOf.constEnd() ? QString() : root.absoluteFilePath(at.value());
                    });
                    data = QByteArray::fromStdString(model.dump(1));
                }
                entries.emplace_back(name, data);
            }
            QTemporaryDir scratch;
            const QString made = scratch.filePath(QStringLiteral("copy"));
            if (!scratch.isValid() || !doc::writeArchive(made, entries, error)) {
                return {};
            }
            QFile again(made);
            if (!again.open(QIODevice::ReadOnly)) {
                return fail(tr("%1 could not be read: %2").arg(QDir::toNativeSeparators(made), again.errorString()));
            }
            content = again.readAll();
        }
        written.emplace_back(place, content);
    }
    if (zipped) {
        return doc::writeArchive(target, written, error) ? clean(target) : QString();
    }
    const bool wasThere = QFileInfo::exists(folder);
    for (const auto& [place, content] : written) {
        const QString path = root.absoluteFilePath(place);
        QString why;
        if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !doc::writeFileSafely(path, content, &why)) {
            if (!wasThere) { // all in it was made here
                QDir(folder).removeRecursively();
            }
            for (const auto& [other, bytes] : written) {
                QFile::remove(root.absoluteFilePath(other));
            }
            return fail(why.isEmpty() ? tr("%1 could not be made.").arg(QDir::toNativeSeparators(QFileInfo(path).absolutePath())) : why);
        }
    }
    return root.absoluteFilePath(QFileInfo(source).fileName());
}

} // namespace bl::drawing
