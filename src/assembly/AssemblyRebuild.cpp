#include "assembly/AssemblyRebuild.h"

#include "assembly/AssemblyFile.h"
#include "assembly/Context.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "doc/Archive.h"
#include "doc/Configurations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QObject>
#include <QStringList>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>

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
    if (entry.modified != modified) {
        return false;
    }
    if (!entry.assembly) {
        return true;
    }
    const auto& used = entry.assembly->components;
    return std::all_of(used.begin(), used.end(), [this](const Component& c) {
        return c.suppressed || (QFileInfo::exists(c.file) ? get(c.file, c.configuration).part : nullptr) == c.opened;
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
    if (const auto it = m_entries.find(key); it != m_entries.end() && (it->second.live ? isLive(file) : current(it->second, modified))) {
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

const PartCache::Entry& PartCache::get(const QString& file, const QString& name) {
    const auto& source = get(file);
    if (name.isEmpty() || !source.part) {
        return source;
    }
    if (!source.assembly && source.part->activeConfiguration == name && source.part->configurationError.isEmpty()) {
        return source;
    }
    auto& variant = source.variants[name];
    if (!variant) {
        variant = std::make_shared<Entry>();
        if (source.assembly || !doc::configuration(*source.part, name)) {
            variant->error = QObject::tr("Configuration %1 is missing from %2. Choose another configuration.")
                                 .arg(name, QFileInfo(file).fileName());
        } else {
            auto part = std::make_shared<doc::PartModel>(*source.part);
            part->activeConfiguration = name;
            doc::rebuild(*part, source.part.get());
            if (part->configurationError.isEmpty()) {
                variant->part = std::move(part);
            } else {
                variant->error = part->configurationError;
            }
        }
    }
    return *variant;
}

bool PartCache::isLive(const QString& file) const {
    const auto it = m_entries.find(keyOf(file));
    return it != m_entries.end() && it->second.live &&
           (!it->second.open || (it->second.source && samePath(it->second.source->filePath(), file)));
}

void PartCache::put(const QString& file, std::shared_ptr<const doc::PartModel> part, doc::DocumentBase* source) {
    Entry& entry = m_entries[keyOf(file)];
    entry.part = std::move(part);
    entry.variants.clear();
    entry.assembly.reset();
    entry.error.clear();
    entry.modified = QFileInfo(file).lastModified();
    entry.live = true;
    entry.open = source != nullptr;
    entry.source = source;
}

void PartCache::forget(const QString& file) { m_entries.erase(keyOf(file)); }

QUuid partFileId(const QString& path) {
    const std::optional<std::map<QString, QByteArray>> archive = doc::readPartEntries(path);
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

bool samePath(const QString& a, const QString& b) { return keyOf(a) == keyOf(b); }

bool usesFile(const AssemblyModel& model, const QString& path) {
    return !path.isEmpty() && std::any_of(model.components.begin(), model.components.end(), [&path](const Component& c) {
        return samePath(c.file, path) || (c.assembly && usesFile(*c.assembly, path));
    });
}

QString movedFile(const std::map<QUuid, QStringList>& found, const QUuid& id, const QString& file, QString& note) {
    const auto it = found.find(id);
    if (it == found.end()) {
        return {};
    }
    const QString name = QFileInfo(file).fileName();
    QStringList same;
    for (const QString& path : it->second) {
        if (QFileInfo(path).fileName().compare(name, Qt::CaseInsensitive) == 0) {
            same << path;
        }
    }
    const QString& now = same.isEmpty() ? it->second.front() : same.front();
    if (same.size() > 1) {
        note = QObject::tr("%1 was moved, and is in more than one folder now. The one used is %2.")
                   .arg(name, QDir::toNativeSeparators(now));
    } else if (same.isEmpty()) {
        note = QObject::tr("%1 is not there any more. %2, a copy of it or its new name, is used instead.")
                   .arg(name, QDir::toNativeSeparators(now));
    }
    return now;
}

std::map<QUuid, QStringList> partFilesIn(const QString& folder) {
    std::map<QUuid, QStringList> out;
    constexpr int kMostFiles = 5000; // a whole drive is not searched
    int seen = 0;
    QDirIterator it(folder,
                    QStringList{QStringLiteral("*.%1").arg(QLatin1String(doc::kPartExtension)),
                                QStringLiteral("*.%1").arg(QLatin1String(kAssemblyExtension))},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext() && seen++ < kMostFiles) {
        const QString path = it.next();
        if (const QUuid id = partFileId(path); !id.isNull()) {
            out[id] << path;
        }
    }
    return out;
}

namespace {

// Where a pattern's copies go, in the assembly's coordinates; nullopt (with `why`) if its direction
// is gone or is no direction.
std::optional<gp_Ax1> patternAxis(const AssemblyModel& model, const ComponentPattern& p, QString& why) {
    const Component* owner = p.direction.component.isNull() ? nullptr : model.component(p.direction.component);
    if (!p.direction.component.isNull() && (!owner || !owner->part)) {
        why = QObject::tr("The component its direction is on is gone.");
        return std::nullopt;
    }
    const MateGeometry g = mateGeometry(p.direction, owner ? owner->part.get() : nullptr);
    if (!g.primitive) {
        why = g.why.isEmpty() ? QObject::tr("Its direction is gone.") : g.why;
        return std::nullopt;
    }
    using Kind = solver::Primitive::Kind;
    const solver::Primitive& prim = *g.primitive;
    const bool axis = prim.kind == Kind::Line || prim.kind == Kind::Cylinder || prim.kind == Kind::Circle || prim.kind == Kind::Cone;
    const bool plane = prim.kind == Kind::Plane;
    switch (p.kind) {
    case ComponentPattern::Kind::Linear:
        if (!axis && !plane) {
            why = QObject::tr("A linear pattern goes along a straight edge, an axis or a flat face's normal.");
            return std::nullopt;
        }
        break;
    case ComponentPattern::Kind::Circular:
        if (!axis) {
            why = QObject::tr("A circular pattern goes round an axis: a cylindrical face, a circular edge or a straight edge.");
            return std::nullopt;
        }
        break;
    case ComponentPattern::Kind::Mirror:
        if (!plane) {
            why = QObject::tr("Components are mirrored about a flat face or a plane.");
            return std::nullopt;
        }
        break;
    }
    gp_Ax1 out(gp_Pnt(prim.point.x(), prim.point.y(), prim.point.z()), gp_Dir(prim.direction.x(), prim.direction.y(), prim.direction.z()));
    if (owner) {
        out.Transform(owner->placement.trsf());
    }
    if (p.reverse) {
        out.Reverse();
    }
    return out;
}

// Where the pattern puts `copy` of `seed`.
Placement copyPlacement(const ComponentPattern& p, const gp_Ax1& axis, const Component& seed, const Component& copy) {
    gp_Trsf t;
    switch (p.kind) {
    case ComponentPattern::Kind::Linear: t.SetTranslation(gp_Vec(axis.Direction()) * (p.spacing * copy.copy)); break;
    case ComponentPattern::Kind::Circular:
        t.SetRotation(axis, (p.spacing == 0.0 ? 360.0 / p.count : p.spacing) * copy.copy * std::numbers::pi / 180.0);
        break;
    case ComponentPattern::Kind::Mirror:
        // Two mirrors make a turn: the plane's, and one of the part's own (see turnOver()).
        t.SetMirror(gp_Ax2(axis.Location(), axis.Direction()));
        return Placement::of(t * seed.placement.trsf() * copy.turnOver);
    }
    return Placement::of(t * seed.placement.trsf());
}

// Which of a part's own planes (through the middle of its box, square to its X, Y and Z) it is the
// same on both sides of. The sides are compared by the centre of the volume and the products of
// inertia, which a part that is the same on both sides cannot tell apart.
struct Symmetry {
    std::array<bool, 3> same{};
    gp_Pnt middle;
};

Symmetry symmetryOf(const doc::PartModel& part) {
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    for (const doc::Body& b : part.bodies) {
        if (!b.shape.IsNull()) {
            builder.Add(all, b.shape);
        }
    }
    const kernel::MassProperties m = kernel::massProperties(all, 1.0);
    const Extent extent = extentOf(part);
    const double largest = std::max({m.principal[0], m.principal[1], m.principal[2], 1e-12});
    Symmetry out;
    out.middle = gp_Pnt(extent.middle.x(), extent.middle.y(), extent.middle.z());
    for (int i = 0; i < 3 && m.hasVolume; ++i) {
        out.same[i] = std::abs(m.centre.Coord(i + 1) - extent.middle[i]) <= 1e-6 * extent.size;
        for (int j = 0; j < 3; ++j) {
            out.same[i] = out.same[i] && (j == i || std::abs(m.inertia[i][j]) <= 1e-6 * largest);
        }
    }
    return out;
}

// The mirror in one of the part's own planes that, after the mirror in `normal`, places a copy of
// `seed`: the plane the part is the same on both sides of, nearest square to `normal`; if there is
// none, the nearest square (the copy is turned over, not mirrored) and `symmetric` is false.
gp_Trsf turnOver(const Component& seed, const Symmetry& symmetry, const gp_Dir& normal, bool& symmetric) {
    const gp_Dir local = normal.Transformed(seed.placement.trsf().Inverted());
    std::array<int, 3> order{0, 1, 2};
    std::ranges::stable_sort(order, [&local](int a, int b) { return std::abs(local.Coord(a + 1)) > std::abs(local.Coord(b + 1)); });
    const auto it = std::ranges::find_if(order, [&symmetry](int i) { return symmetry.same[i]; });
    symmetric = it != order.end();
    const int axis = symmetric ? *it : order[0];
    gp_Trsf t;
    t.SetMirror(gp_Ax2(symmetry.middle, gp_Dir(axis == 0 ? 1 : 0, axis == 1 ? 1 : 0, axis == 2 ? 1 : 0)));
    return t;
}

} // namespace

void makeCopies(AssemblyModel& model) {
    std::erase_if(model.components, [](const Component& c) { return c.isCopy(); });
    std::map<const doc::PartModel*, Symmetry> symmetries; // each part worked out once
    for (ComponentPattern& p : model.patterns) {
        p.message.clear();
        if (p.suppressed) {
            continue;
        }
        if (p.count < 2) {
            p.message = QObject::tr("A pattern has at least 2 of each component: the one there is and a copy.");
            continue;
        }
        if (p.count > kMaxPatternCount) {
            p.message = QObject::tr("A pattern has up to %1 of each component.").arg(kMaxPatternCount);
            continue;
        }
        QString why;
        const std::optional<gp_Ax1> axis = patternAxis(model, p, why);
        if (!axis) {
            p.message = why;
            continue;
        }
        int seeds = 0;
        QStringList turned;
        const int count = p.kind == ComponentPattern::Kind::Mirror ? 2 : p.count;
        for (const QUuid& id : p.seeds) {
            const Component* found = model.component(id);
            if (!found || found->isCopy() || found->suppressed) {
                continue;
            }
            ++seeds;
            const Component seed = *found; // the vector grows below
            gp_Trsf over;
            if (p.kind == ComponentPattern::Kind::Mirror && seed.part) {
                bool symmetric = true;
                auto [known, fresh] = symmetries.try_emplace(seed.part.get());
                if (fresh) {
                    known->second = symmetryOf(*seed.part);
                }
                over = turnOver(seed, known->second, axis->Direction(), symmetric);
                if (!symmetric) {
                    turned << seed.name;
                }
            }
            for (int k = 1; k < count; ++k) {
                Component c = seed;
                c.id = QUuid::createUuidV5(p.id, seed.id.toByteArray() + QByteArray::number(k));
                c.name = p.kind == ComponentPattern::Kind::Mirror ? QStringLiteral("%1 (mirrored)").arg(seed.name)
                                                                 : QStringLiteral("%1 #%2").arg(seed.name).arg(k + 1);
                c.fixed = true;
                c.freedom = 0;
                c.pattern = p.id;
                c.seed = seed.id;
                c.copy = k;
                c.turnOver = over;
                c.placement = copyPlacement(p, *axis, seed, c);
                model.components.push_back(std::move(c));
            }
        }
        if (seeds == 0) {
            p.message = QObject::tr("None of its components is there.");
        } else if (!turned.isEmpty()) {
            p.message = QObject::tr("%1 is not the same on both sides of any of its own planes: its copy is turned "
                                    "over, not its mirror image.")
                            .arg(turned.join(QStringLiteral(", ")));
        }
    }
}

bool placeCopies(AssemblyModel& model) {
    std::map<QUuid, std::optional<gp_Ax1>> axes;
    bool moved = false;
    for (Component& c : model.components) {
        if (!c.isCopy()) {
            continue;
        }
        const ComponentPattern* p = model.pattern(c.pattern);
        const Component* seed = model.component(c.seed);
        if (!p || !seed) {
            continue;
        }
        auto [axis, fresh] = axes.try_emplace(p->id);
        if (fresh) {
            QString why;
            axis->second = patternAxis(model, *p, why);
        }
        if (!axis->second) {
            continue;
        }
        const Placement placed = copyPlacement(*p, *axis->second, *seed, c);
        const bool same = placed.position.IsEqual(c.placement.position, 1e-9) &&
                          std::abs(std::abs(placed.rotation.Dot(c.placement.rotation)) - 1.0) < 1e-12;
        if (!same) {
            c.placement = placed;
            moved = true;
        }
    }
    return moved;
}

namespace {

bool samePlace(const Placement& a, const Placement& b) {
    return a.position.IsEqual(b.position, 1e-6) && std::abs(std::abs(a.rotation.Dot(b.rotation)) - 1.0) < 1e-12;
}

// A part made in place, one of the components it refers to, and how they sit.
struct InContext {
    QUuid owner, source;
    Placement seen;
};

std::vector<InContext> placesInContext(const AssemblyModel& model) {
    std::vector<InContext> out;
    for (const Component& c : model.components) {
        if (!c.part || c.isCopy()) {
            continue;
        }
        for (const doc::ExternalReference& ref : c.part->external) {
            const Component* source = ref.assembly == model.fileId && ref.owner == c.id && !ref.frozen ? model.component(ref.source) : nullptr;
            if (source) {
                out.push_back({c.id, source->id, Placement::of(relativePlacement(c, *source))});
            }
        }
    }
    return out;
}

// The owners that do not sit on their sources as they did.
std::vector<QUuid> movedInContext(const AssemblyModel& model, const std::vector<InContext>& sat) {
    std::vector<QUuid> out;
    for (const InContext& i : sat) {
        if (!samePlace(i.seen, Placement::of(relativePlacement(*model.component(i.owner), *model.component(i.source)))) &&
            std::ranges::find(out, i.owner) == out.end()) {
            out.push_back(i.owner);
        }
    }
    return out;
}

} // namespace

void rebuild(AssemblyModel& model, PartCache& cache, const QString& folder, const QString& file) {
    const auto started = std::chrono::steady_clock::now();
    const PartCache::Opening opening(cache, file);
    std::erase_if(model.components, [](const Component& c) { return c.isCopy(); }); // made again below
    std::optional<std::map<QUuid, QStringList>> byId; // searched once, when a file is missing
    for (Component& c : model.components) {
        c.part.reset();
        c.opened.reset();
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
            if (const QString now = movedFile(*byId, c.fileId, c.file, c.message); !now.isEmpty()) {
                spdlog::info("assembly: {} moved to {}", c.file.toStdString(), now.toStdString());
                c.file = now;
            }
        }
        if (!QFileInfo::exists(c.file)) {
            c.state = ComponentState::Missing;
            c.message = QObject::tr("%1 is not there any more.").arg(QDir::toNativeSeparators(c.file));
            continue;
        }
        const PartCache::Entry& entry = cache.get(c.file, c.configuration);
        if (!entry.part) {
            c.state = ComponentState::Failed;
            c.message = entry.error;
            continue;
        }
        c.part = c.opened = entry.part;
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
    makeCopies(model);
    for (Mate& m : model.mates) {
        m.fights.clear();
    }
    std::vector<Placement> before;
    for (const Component& c : model.components) {
        before.push_back(c.placement);
    }
    auto result = solve(model);
    // Parts made in place follow their sources, which can move what the mates hold, and that the parts:
    // until nothing moves any more.
    std::vector<QUuid> running;
    for (int round = 0; round < 3; ++round) {
        const auto sat = placesInContext(model);
        if (sat.empty() || !refreshReferences(model)) {
            running.clear();
            break;
        }
        result = solve(model);
        running = movedInContext(model, sat);
        if (running.empty()) {
            break;
        }
    }
    if (!running.empty()) {
        // A mate that moves such a part off what it was made on never holds: the part's shape goes
        // back there as far as the mate moves it. Without those mates.
        for (size_t i = 0; i < model.components.size(); ++i) {
            model.components[i].placement = before[i];
        }
        refreshReferences(model);
        for (Mate& m : model.mates) {
            const auto owner = std::ranges::find_if(running, [&m](const QUuid& id) {
                return m.refs[0].component == id || m.refs[1].component == id;
            });
            if (owner == running.end() || m.suppressed) {
                continue;
            }
            AssemblyModel alone = model;
            for (Mate& other : alone.mates) {
                other.suppressed = other.id != m.id;
            }
            solve(alone);
            const bool moves = std::ranges::any_of(model.components, [&alone](const Component& c) {
                return !samePlace(c.placement, alone.component(c.id)->placement);
            });
            if (moves) {
                m.fights = QObject::tr("%1 was made in place and follows the part it was made on, so this mate can never hold. "
                                       "Freeze its references to place it with mates.")
                               .arg(model.component(*owner)->name);
            }
        }
        result = solve(model);
        refreshReferences(model);
    }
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
    if (!m.fights.isEmpty()) {
        setState(m, MateState::Conflicting, m.fights);
        return std::nullopt;
    }
    solver::Mate s;
    s.type = m.type;
    s.alignment = m.alignment;
    s.flip = m.flip;
    s.value = m.value;
    s.value2 = m.value2;
    s.limited = m.limited;
    s.minimum = m.minimum;
    s.maximum = m.maximum;
    const bool mechanism = m.type == MateType::Slot || m.type == MateType::Cam;
    std::array<const MateGeometry*, 2> found{};
    std::array<std::shared_ptr<const doc::PartModel>, 2> parts;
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
        parts[k] = c ? c->part : nullptr;
        found[k] = &resolvedGeometry(m, k, parts[k]);
    }
    if (mechanism) {
        // The slot's or cam's side as the slot or cam its face belongs to.
        const std::array<const MateGeometry*, 2> as{&resolvedMechanism(m, 0, parts[0]), &resolvedMechanism(m, 1, parts[1])};
        const int side = mechanismSide(m.type, found, as);
        if (side < 0) {
            for (const MateGeometry* g : found) {
                if (g->status == kernel::RefStatus::Missing) {
                    setState(m, MateState::Broken, g->why);
                    return std::nullopt;
                }
            }
            setState(m, MateState::Unsupported, (as[1]->why.isEmpty() ? as[0] : as[1])->why);
            return std::nullopt;
        }
        found[static_cast<size_t>(side)] = as[static_cast<size_t>(side)];
    }
    for (size_t k = 0; k < 2; ++k) {
        const MateGeometry& g = *found[k];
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
    if (m.limited && ((m.type == MateType::Hinge && std::abs(m.maximum - m.minimum) >= 360.0) ||
                      (m.type == MateType::Angle && std::max(m.minimum, m.maximum) > 180.0))) {
        m.message = m.type == MateType::Hinge ? QObject::tr("Limits a whole turn or more apart hold nothing: set them closer together.")
                                              : QObject::tr("Two directions are 0 to 180 degrees apart. Use a hinge for wider limits.");
        m.warning = true;
    }
    if (m.type == MateType::Hinge || m.drivenTurn) {
        if (m.drivenTurn && (s.geometry[0].kind == solver::Primitive::Kind::Sphere ||
                             s.geometry[1].kind == solver::Primitive::Kind::Sphere)) {
            setState(m, MateState::Unsupported, QObject::tr("A sphere has no axis to turn about."));
            return std::nullopt;
        }
        s.drivenTurn = m.drivenTurn;
        if (m.turned) {
            s.turned = {m.turned->first, vec(m.turned->second)};
        }
        // A direction across the first side's axis, and the second's that lined up with it when the
        // hinge was made: its angle is 0 there.
        const Vec3 across = s.geometry[0].direction.unitOrthogonal();
        gp_Vec second(across.x(), across.y(), across.z());
        second.Transform(m.lock.trsf().Inverted());
        s.across = {across, vec(second.XYZ())};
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

void orient(const AssemblyModel& model, Mate& mate, std::optional<bool> flip) {
    const SolverParts in = solverParts(model);
    Mate probe = mate;
    if (const std::optional<solver::Mate> s = solverMate(model, in, probe)) {
        const solver::Orientation o = solver::closestOrientation(*s, in.parts, flip);
        mate.alignment = o.alignment;
        mate.flip = o.flip;
    }
}

static solver::Result solveOnce(AssemblyModel& model, const std::optional<Drag>& drag);

solver::Result solve(AssemblyModel& model, const std::optional<Drag>& drag) {
    for (Component& c : model.components) {
        c.turned = gp_Vec();
    }
    solver::Result result = solveOnce(model, drag);
    // Copies follow their seeds; what is mated to a copy follows it in turn.
    if (placeCopies(model)) {
        result = solveOnce(model, drag);
        placeCopies(model);
    }
    explode(model);
    return result;
}

void explode(AssemblyModel& model) {
    model.explodeLines.clear();
    for (Component& c : model.components) {
        c.exploded = gp_Vec();
    }
    for (ExplodedView& v : model.explodedViews) {
        v.message.clear();
    }
    ExplodedView* v = model.explodedView(model.exploded);
    if (!v) {
        return;
    }
    std::map<const doc::PartModel*, gp_Pnt> middles; // of each part, in its own coordinates
    const auto middleOf = [&middles](const Component& c) {
        auto it = middles.find(c.part.get());
        if (it == middles.end()) {
            const Extent e = extentOf(*c.part);
            it = middles.emplace(c.part.get(), gp_Pnt(e.middle.x(), e.middle.y(), e.middle.z())).first;
        }
        return it->second.Transformed(c.shown());
    };
    QStringList problems;
    for (size_t i = 0; i < v->steps.size(); ++i) {
        const ExplodeStep& s = v->steps[i];
        ComponentPattern along; // the same directions as a row of copies
        along.direction = s.direction;
        along.reverse = s.reverse;
        QString why;
        const std::optional<gp_Ax1> axis = patternAxis(model, along, why);
        if (!axis) {
            problems << QObject::tr("Step %1: %2").arg(i + 1).arg(why);
            continue;
        }
        const gp_Vec move = gp_Vec(axis->Direction()) * s.distance;
        for (const QUuid& id : s.components) {
            Component* c = model.component(id);
            if (!c || c->suppressed) {
                continue;
            }
            if (!c->part) {
                c->exploded += move;
                continue;
            }
            const gp_Pnt from = middleOf(*c);
            c->exploded += move;
            if (v->lines && !c->hidden && s.distance != 0.0) {
                model.explodeLines.push_back({from, middleOf(*c), c->id});
            }
        }
    }
    v->message = problems.join(QLatin1Char('\n'));
}

static solver::Result solveOnce(AssemblyModel& model, const std::optional<Drag>& drag) {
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
                                    drag->sight ? vec(drag->sight->XYZ()) : solver::Vec3(solver::Vec3::Zero()), {}};
            for (const auto& [local, world] : drag->also) {
                target->also.emplace_back(vec(local.XYZ()), vec(world.XYZ()));
            }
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
            c.turned += gp_Vec(xyzOf(result.turned[i]));
        }
        c.freedom = result.freedom[i];
    }
    for (size_t k = 0; k < solved.size(); ++k) {
        Mate& m = *solved[k];
        if (m.drivenTurn && result.turns[k]) {
            m.turned = {result.turns[k]->first, xyzOf(result.turns[k]->second)};
        }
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
