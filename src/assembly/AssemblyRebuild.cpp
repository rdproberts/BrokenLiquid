#include "assembly/AssemblyRebuild.h"

#include "assembly/AssemblyFile.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "doc/Archive.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QObject>
#include <QStringList>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>

namespace bl::assembly {
namespace {

using solver::Vec3;

QString keyOf(const QString& file) {
    const QString path = QDir::cleanPath(QFileInfo(file).absoluteFilePath());
#ifdef Q_OS_WIN
    return path.toLower(); // one entry per file whatever the case it is spelled in
#else
    return path;
#endif
}

Vec3 vec(const gp_XYZ& v) { return {v.X(), v.Y(), v.Z()}; }
gp_XYZ xyzOf(const Vec3& v) { return {v.x(), v.y(), v.z()}; }

solver::Pose poseOf(const Placement& p) {
    solver::Pose pose;
    const gp_Quaternion& q = p.rotation;
    pose.rotation = Eigen::Quaterniond(q.W(), q.X(), q.Y(), q.Z()).normalized();
    pose.position = vec(p.position);
    return pose;
}

Placement placementOf(const solver::Pose& pose) {
    Placement p;
    const Eigen::Quaterniond q = pose.rotation.normalized();
    p.rotation = gp_Quaternion(q.x(), q.y(), q.z(), q.w());
    p.position = xyzOf(pose.position);
    return p;
}

// Part and assembly files below `folder` by their file id, for finding moved files.
std::map<QUuid, QString> partFilesIn(const QString& folder) {
    std::map<QUuid, QString> out;
    constexpr int kMostFiles = 5000; // a whole drive is not searched
    int seen = 0;
    QDirIterator it(folder,
                    QStringList{QStringLiteral("*.%1").arg(QLatin1String(doc::kPartExtension)),
                                QStringLiteral("*.%1").arg(QLatin1String(kAssemblyExtension))},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext() && seen++ < kMostFiles) {
        const QString path = it.next();
        if (const QUuid id = partFileId(path); !id.isNull()) {
            out.try_emplace(id, path);
        }
    }
    return out;
}

void setState(Mate& mate, MateState state, const QString& message) {
    mate.state = state;
    mate.message = message;
    mate.warning = false;
}

} // namespace

PartCache::Opening::Opening(PartCache& cache, const QString& file) : m_cache(cache), m_open(!file.isEmpty()) {
    if (m_open) {
        m_cache.m_opening.push_back(keyOf(file));
    }
}
PartCache::Opening::~Opening() {
    if (m_open) {
        m_cache.m_opening.pop_back();
    }
}

// Whether the entry still stands for its file (last changed `modified`) and, for an assembly, for the
// files it uses.
bool PartCache::current(const Entry& entry, const QDateTime& modified) {
    if (entry.live) {
        return true;
    }
    if (entry.modified != modified) {
        return false;
    }
    if (!entry.assembly) {
        return true;
    }
    const auto& used = entry.assembly->components;
    return std::all_of(used.begin(), used.end(), [this](const Component& c) {
        return c.suppressed || (QFileInfo::exists(c.file) ? get(c.file).part : nullptr) == c.part;
    });
}

const PartCache::Entry& PartCache::get(const QString& file) {
    const QString key = keyOf(file);
    if (std::find(m_opening.begin(), m_opening.end(), key) != m_opening.end()) {
        m_circular.error = QObject::tr("%1 cannot be used inside itself.").arg(QFileInfo(file).fileName());
        return m_circular;
    }
    const Opening opening(*this, file);
    const QDateTime modified = QFileInfo(file).lastModified();
    if (const auto it = m_entries.find(key); it != m_entries.end() && current(it->second, modified)) {
        return it->second;
    }
    const auto started = std::chrono::steady_clock::now();
    Entry entry;
    entry.modified = modified;
    if (isAssemblyFile(file)) {
        LoadedAssembly loaded = loadAssembly(file);
        if (!loaded.ok) {
            entry.error = loaded.error;
        } else {
            rebuild(loaded.model, *this, QFileInfo(file).absolutePath());
            entry.part = std::make_shared<doc::PartModel>(asPart(loaded.model));
            entry.assembly = std::make_shared<AssemblyModel>(std::move(loaded.model));
        }
    } else {
        doc::LoadedPart loaded = doc::loadPart(file);
        if (!loaded.ok) {
            entry.error = loaded.error;
        } else {
            auto part = std::make_shared<doc::PartModel>(std::move(loaded.model));
            doc::rebuild(*part);
            entry.part = std::move(part);
        }
    }
    if (entry.part) {
        spdlog::info("assembly: built {} in {} ms", file.toStdString(),
                     std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
    }
    return m_entries[key] = std::move(entry);
}

void PartCache::put(const QString& file, std::shared_ptr<const doc::PartModel> part) {
    Entry& entry = m_entries[keyOf(file)];
    entry.part = std::move(part);
    entry.assembly.reset();
    entry.error.clear();
    entry.modified = QFileInfo(file).lastModified();
    entry.live = true;
}

void PartCache::forget(const QString& file) { m_entries.erase(keyOf(file)); }

QUuid partFileId(const QString& path) {
    const std::optional<std::map<QString, QByteArray>> archive = doc::readArchive(path);
    if (!archive) {
        return {};
    }
    const auto it = archive->find(QStringLiteral("model.json"));
    if (it == archive->end()) {
        return {};
    }
    const nlohmann::json model = nlohmann::json::parse(it->second.toStdString(), nullptr, false);
    if (!model.is_object() || !model.contains("fileId") || !model.at("fileId").is_string()) {
        return {};
    }
    return QUuid::fromString(QString::fromStdString(model.at("fileId").get<std::string>()));
}

void rebuild(AssemblyModel& model, PartCache& cache, const QString& folder, const QString& file) {
    const auto started = std::chrono::steady_clock::now();
    const PartCache::Opening opening(cache, file);
    std::optional<std::map<QUuid, QString>> byId; // searched once, when a file is missing
    for (Component& c : model.components) {
        c.part.reset();
        c.assembly.reset();
        c.state = ComponentState::Ok;
        c.message.clear();
        if (c.suppressed) {
            continue;
        }
        if (!QFileInfo::exists(c.file) && !c.fileId.isNull() && !folder.isEmpty()) {
            if (!byId) {
                byId = partFilesIn(folder);
            }
            if (const auto it = byId->find(c.fileId); it != byId->end()) {
                spdlog::info("assembly: {} moved to {}", c.file.toStdString(), it->second.toStdString());
                c.file = it->second;
            }
        }
        if (!QFileInfo::exists(c.file)) {
            c.state = ComponentState::Missing;
            c.message = QObject::tr("%1 is not there any more.").arg(QDir::toNativeSeparators(c.file));
            continue;
        }
        const PartCache::Entry& entry = cache.get(c.file);
        if (!entry.part) {
            c.state = ComponentState::Failed;
            c.message = entry.error;
            continue;
        }
        c.part = entry.part;
        c.assembly = entry.assembly;
        if (c.assembly) {
            const auto& inside = c.assembly->components;
            const auto lost = std::count_if(inside.begin(), inside.end(), [](const Component& i) {
                return i.state != ComponentState::Ok || (!i.suppressed && !i.message.isEmpty());
            });
            if (lost > 0) {
                c.message = QObject::tr("%n component(s) in it could not be opened.", nullptr, static_cast<int>(lost));
            }
        }
        if (c.fileId.isNull()) {
            c.fileId = entry.part->fileId;
        }
    }
    const solver::Result result = solve(model);
    spdlog::info("assembly: rebuilt {} components, {} mates in {} ms ({} solver iterations)", model.components.size(),
                 model.mates.size(),
                 std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count(),
                 result.iterations);
}

namespace {

// The solver's view of the components that take part: loaded and not suppressed.
struct SolverParts {
    std::vector<solver::Part> parts;
    std::map<QUuid, int> index; // component id -> part
};

SolverParts solverParts(const AssemblyModel& model) {
    SolverParts out;
    std::map<const doc::PartModel*, Extent> extents;
    for (const Component& c : model.components) {
        if (c.suppressed || !c.part) {
            continue;
        }
        auto [extent, fresh] = extents.try_emplace(c.part.get());
        if (fresh) {
            extent->second = extentOf(*c.part);
        }
        solver::Part p;
        p.pose = poseOf(c.placement);
        p.fixed = c.fixed;
        p.pivot = extent->second.middle;
        p.size = extent->second.size;
        out.index[c.id] = static_cast<int>(out.parts.size());
        out.parts.push_back(p);
    }
    return out;
}

// The solver's form of `m`; nullopt (with m's state and message saying why) when it cannot take part.
std::optional<solver::Mate> solverMate(const AssemblyModel& model, const SolverParts& in, Mate& m) {
    setState(m, MateState::Ok, {});
    if (m.suppressed) {
        m.state = MateState::Suppressed;
        return std::nullopt;
    }
    solver::Mate s;
    s.type = m.type;
    s.alignment = m.alignment;
    s.flip = m.flip;
    s.value = m.value;
    for (size_t k = 0; k < 2; ++k) {
        const MateRef& ref = m.refs[k];
        const Component* c = nullptr;
        if (!ref.component.isNull()) {
            c = model.component(ref.component);
            if (!c) {
                setState(m, MateState::Broken, QObject::tr("A component it mates was deleted."));
                return std::nullopt;
            }
            if (c->suppressed) {
                setState(m, MateState::Suppressed, QObject::tr("%1 is suppressed.").arg(c->name));
                return std::nullopt;
            }
            if (!c->part) {
                setState(m, MateState::Broken, QObject::tr("%1 is not loaded.").arg(c->name));
                return std::nullopt;
            }
            s.parts[k] = in.index.at(c->id);
        }
        const MateGeometry& g = resolvedGeometry(m, k, c ? c->part : nullptr);
        if (!g.primitive) {
            setState(m, MateState::Broken, g.why);
            return std::nullopt;
        }
        if (!g.why.isEmpty()) {
            m.message = g.why;
            m.warning = true;
        }
        s.geometry[k] = *g.primitive;
    }
    if (s.parts[0] == s.parts[1]) {
        setState(m, MateState::Unsupported, QObject::tr("Both sides are on the same component."));
        return std::nullopt;
    }
    if (m.type == MateType::Lock) {
        // Three points of the first part, and where the lock keeps them in the second's coordinates.
        const solver::Part& reference = in.parts[static_cast<size_t>(s.parts[0] >= 0 ? s.parts[0] : s.parts[1])];
        const Vec3 pivot = s.parts[0] >= 0 ? reference.pivot : Vec3::Zero();
        s.lockFirst = {pivot, pivot + reference.size * Vec3::UnitX(), pivot + reference.size * Vec3::UnitY()};
        const gp_Trsf toSecond = m.lock.trsf().Inverted();
        for (size_t i = 0; i < 3; ++i) {
            gp_XYZ p = xyzOf(s.lockFirst[i]);
            toSecond.Transforms(p);
            s.lockSecond[i] = vec(p);
        }
    }
    return s;
}

} // namespace

void orient(const AssemblyModel& model, Mate& mate) {
    const SolverParts in = solverParts(model);
    Mate probe = mate;
    if (const std::optional<solver::Mate> s = solverMate(model, in, probe)) {
        const solver::Orientation o = solver::closestOrientation(*s, in.parts);
        mate.alignment = o.alignment;
        mate.flip = o.flip;
    }
}

solver::Result solve(AssemblyModel& model, const std::optional<Drag>& drag) {
    const SolverParts in = solverParts(model);
    std::vector<solver::Mate> mates;
    std::vector<Mate*> solved; // the model's mate for each solver mate
    for (Mate& m : model.mates) {
        if (std::optional<solver::Mate> s = solverMate(model, in, m)) {
            mates.push_back(*s);
            solved.push_back(&m);
        }
    }

    std::optional<solver::Target> target;
    if (drag) {
        if (const auto it = in.index.find(drag->component); it != in.index.end()) {
            target = solver::Target{it->second, vec(drag->local.XYZ()), vec(drag->world.XYZ()),
                                    drag->sight ? vec(drag->sight->XYZ()) : solver::Vec3(solver::Vec3::Zero())};
        }
    }
    solver::Result result = solver::solve(in.parts, mates, target);

    for (Component& c : model.components) {
        c.freedom = c.fixed ? 0 : 6;
        const auto it = in.index.find(c.id);
        if (it == in.index.end()) {
            continue;
        }
        const size_t i = static_cast<size_t>(it->second);
        if (!c.fixed) {
            c.placement = placementOf(result.poses[i]);
        }
        c.freedom = result.freedom[i];
    }
    for (size_t k = 0; k < solved.size(); ++k) {
        Mate& m = *solved[k];
        switch (result.mates[k]) {
        case solver::MateStatus::Ok: break;
        case solver::MateStatus::Redundant:
            setState(m, MateState::Redundant, QObject::tr("Adds nothing: the other mates already hold what it would."));
            break;
        case solver::MateStatus::Conflicting: {
            QStringList names;
            for (const int j : result.with[k]) {
                names << solved[static_cast<size_t>(j)]->name;
            }
            setState(m, MateState::Conflicting,
                     names.isEmpty() ? QObject::tr("Cannot hold together with the other mates; not applied.")
                                     : QObject::tr("Cannot hold together with %1; not applied.").arg(names.join(QStringLiteral(", "))));
            break;
        }
        case solver::MateStatus::Unsupported: {
            std::string why;
            solver::supports(m.type, mates[k].geometry[0].kind, mates[k].geometry[1].kind, &why);
            setState(m, MateState::Unsupported, QString::fromStdString(why));
            break;
        }
        }
    }
    return result;
}

} // namespace bl::assembly
