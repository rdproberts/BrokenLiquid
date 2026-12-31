#include "doc/PointFile.h"

#include "core/Paths.h"
#include "doc/Connection.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QObject>
#include <QSaveFile>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <mutex>

namespace bl::doc {
namespace {

using nlohmann::json;

QString digest(const QString& source) {
    QFile file(source);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
    return QString::fromLatin1(hash.result().toHex());
}

json read(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 32 * 1024 * 1024) return {};
    return json::parse(f.readAll().toStdString(), nullptr, false);
}

// Which file the points are of. Kept in mind, as each part that has none looks through all that are in its folder.
struct Owner {
    QString id, name, sum;
};
Owner ownerOf(const QString& path) {
    struct Known {
        qint64 time, size;
        Owner owner;
    };
    static std::mutex guard;
    static QHash<QString, Known> known;
    const QFileInfo file(path);
    const qint64 time = file.lastModified().toMSecsSinceEpoch(), size = file.size();
    {
        const std::scoped_lock lock(guard);
        if (const auto it = known.constFind(path); it != known.cend() && it->time == time && it->size == size) return it->owner;
    }
    const auto j = read(path);
    const auto text = [&](const char* key) {
        return j.is_object() && j.contains(key) && j[key].is_string() ? QString::fromStdString(j[key].get<std::string>()) : QString();
    };
    Owner owner{text("fileId"), text("name"), text("sha256")};
    const std::scoped_lock lock(guard);
    known.insert(path, {time, size, owner});
    return owner;
}

// Look beside the original, then in the personal folder. The latter needs to distinguish
// two different suppliers' files with the same name.
struct Files {
    QFileInfo source;
    QString id, local, own;
    QDir folder;

    Files(const PartModel& m, const QString& path, const QString& personal) : source(path) {
        folder = QDir(personal.isEmpty() ? QString::fromStdWString((paths::configDir() / "points").wstring()) : personal);
        if (source.suffix().compare("blpart", Qt::CaseInsensitive) == 0) {
            id = m.fileId.toString(QUuid::WithoutBraces);
        }
        const auto pathKey = QCryptographicHash::hash(source.absoluteFilePath().toUtf8(), QCryptographicHash::Sha256);
        local = source.absoluteFilePath() + ".blpoints";
        own = folder.filePath((id.isEmpty() ? QString::fromLatin1(pathKey.toHex()) : id) + ".blpoints");
    }

    json record() const {
        json j{{"schema", 1}, {"name", source.fileName().toStdString()}, {"points", json::array()}};
        if (id.isEmpty()) {
            const QString sum = digest(source.absoluteFilePath());
            if (sum.isEmpty()) throw std::runtime_error("The STEP file cannot be read.");
            j["sha256"] = sum.toStdString();
        } else j["fileId"] = id.toStdString();
        return j;
    }

    // The exact path also finds a replacement. Rebuild checks the seats against its faces.
    QString find() const {
        if (QFileInfo(own).isFile()) return own;
        if (QFileInfo(local).isFile()) return local;
        QString sum;
        for (const QDir& dir : {source.absoluteDir(), folder}) {
            for (const auto& leaf : dir.entryList({"*.blpoints"}, QDir::Files)) {
                const auto path = dir.filePath(leaf);
                const auto of = ownerOf(path);
                if (!id.isEmpty()) {
                    if (of.id == id) return path;
                } else if (of.name == source.fileName() && !of.sum.isEmpty()) {
                    if (sum.isEmpty()) sum = digest(source.absoluteFilePath());
                    if (of.sum == sum) return path;
                }
            }
        }
        return {};
    }
};

// Never over something else, or what a newer version wrote.
bool ours(const QString& path) {
    const auto j = read(path);
    return j.is_object() && j.contains("points") && j.contains("schema") && j["schema"] == 1;
}

bool write(const QString& path, const QByteArray& bytes) {
    if (QFileInfo::exists(path) && !ours(path)) return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

using List = std::vector<const Feature*>;
List points(const PartModel& m, const QString& source) {
    List all;
    for (const auto& f : m.features) {
        if (isSeparate(f, source)) all.push_back(&f);
    }
    return all;
}

} // namespace

bool pointSource(const QString& source) {
    auto ext = QFileInfo(source).suffix().toLower();
    return ext == "blpart" || ext == "step" || ext == "stp";
}

bool isSeparate(const Feature& f, const QString& source) {
    const QString& beside = f.connection.beside;
    return f.type == FeatureType::Connection && !beside.isEmpty() && !source.isEmpty() &&
           (beside == source || QFileInfo(beside) == QFileInfo(source));
}

void loadPoints(PartModel& m, const QString& source, const QString& personal) {
    if (!pointSource(source) || !QFileInfo(source).isFile()) return;
    const Files files(m, source, personal);
    const auto path = files.find();
    if (path.isEmpty()) return;
    try {
        const auto j = read(path);
        if (j.at("schema") != 1 || !j.at("points").is_array()) throw std::runtime_error("Unknown points file.");
        std::vector<Feature> extra;
        for (const auto& point : j.at("points")) {
            Feature f;
            f.type = FeatureType::Connection;
            f.id = QUuid::fromString(QString::fromStdString(point.at("id").get<std::string>()));
            f.name = QString::fromStdString(point.at("name").get<std::string>());
            if (f.id.isNull() || m.feature(f.id) || std::ranges::any_of(m.features, [&](const Feature& old) {
                    return old.type == FeatureType::Connection && old.name == f.name;
                })) continue;
            f.suppressed = point.value("suppressed", false);
            f.connection = readPointRecord(point);
            f.connection.beside = source;
            if (!connectionOf(f.connection, {})) throw std::runtime_error("Invalid connection point.");
            extra.push_back(std::move(f));
        }
        if (j.contains("electrical")) {
            m.electrical = electricalFrom(j.at("electrical"));
            m.electrical.beside = source;
        }
        for (auto& f : extra) {
            ++(f.connection.kind == ConnectionKind::Clip ? m.clipCount : m.connectionCount);
            m.features.push_back(std::move(f));
        }
    } catch (const std::exception& e) {
        spdlog::warn("Could not read connection points from {}: {}", path.toStdString(), e.what());
    }
}

bool syncPoints(const PartModel& before, const PartModel& after, const QString& source, QString& error,
                const QString& personal) {
    if (source.isEmpty() || !pointSource(source) || before.fileId != after.fileId) return true;
    auto old = points(before, source), now = points(after, source);
    const bool had = keptBeside(before.electrical, source), has = keptBeside(after.electrical, source);
    if (had == has && (!has || before.electrical == after.electrical) &&
        std::ranges::equal(old, now, [](auto a, auto b) { return a->sameInput(*b); })) return true;
    try {
        if (!QFileInfo(source).isFile()) throw std::runtime_error("Open the source part again before saving points.");
        const Files files(after, source, personal);
        auto j = files.record();
        for (auto f : now) {
            const auto& p = f->connection;
            if (p.at.kind != PointKind::Coordinates || p.out.ref || p.up.ref ||
                (pinCount(p) > 1 && p.corner.kind != PointKind::Coordinates) || !connectionOf(p, {}))
                throw std::runtime_error("Keep separate points as numbers. Clear Follow the model first.");
            auto point = pointRecord(p);
            point["id"] = f->id.toString(QUuid::WithoutBraces).toStdString();
            point["name"] = f->name.toStdString();
            point["suppressed"] = f->suppressed;
            j["points"].push_back(std::move(point));
        }
        if (has) j["electrical"] = electricalJson(after.electrical);
        if (now.empty() && !has) { // leave an empty record if deleting it would uncover an older one
            const bool own = QFileInfo(files.own).isFile();
            const auto& path = own ? files.own : files.local;
            if (!(own && QFileInfo(files.local).isFile()) && ours(path) && QFile::remove(path) && files.find().isEmpty()) return true;
        }
        auto bytes = QByteArray::fromStdString(j.dump(2));
        if (!QFileInfo(files.own).isFile() && QFileInfo(files.source.absolutePath()).isWritable()) {
            // When a native part has been renamed within its folder, update the points we found by id.
            auto path = files.id.isEmpty() ? files.local : files.find();
            if (write(path.isEmpty() ? files.local : path, bytes)) return true;
        }
        if (files.folder.mkpath(".") && write(files.own, bytes)) return true;
        error = QObject::tr("Cannot save points beside %1 or in %2. Check folder permissions.")
                    .arg(source, files.folder.absolutePath());
    } catch (const std::exception& e) {
        error = QString::fromUtf8(e.what());
    }
    return false;
}

bool savePoints(const PartModel& m, const QString& source, QString* error) {
    if (points(m, source).empty() && !keptBeside(m.electrical, source)) return true;
    PartModel none;
    none.fileId = m.fileId;
    QString why;
    if (syncPoints(none, m, source, why)) return true;
    if (error) *error = why;
    return false;
}

} // namespace bl::doc
