#include "assembly/AssemblyRebuild.h"
#include "assembly/Plug.h"

#include "assembly/AssemblyFile.h"
#include "assembly/Context.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "doc/Archive.h"
#include "doc/Configurations.h"
#include "doc/Equations.h"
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
#include <functional>
#include <set>
#include <tuple>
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
    } else if (const PartReader* reader = partReaderFor(file)) {
        entry.part = reader->read(file, entry.error);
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

namespace {
std::vector<std::unique_ptr<const PartReader>>& partReaders() {
    static std::vector<std::unique_ptr<const PartReader>> readers;
    return readers;
}
} // namespace

void addPartReader(PartReader reader) {
    auto& all = partReaders();
    std::erase_if(all, [&](const auto& known) { return known->extension.compare(reader.extension, Qt::CaseInsensitive) == 0; });
    all.push_back(std::make_unique<const PartReader>(std::move(reader)));
}

const PartReader* partReaderFor(const QString& path) {
    const QString extension = QFileInfo(path).suffix();
    for (const auto& reader : partReaders()) {
        if (reader->extension.compare(extension, Qt::CaseInsensitive) == 0) {
            return reader.get();
        }
    }
    return nullptr;
}

QUuid partFileId(const QString& path) {
    if (const PartReader* reader = partReaderFor(path)) {
        return reader->fileId(path);
    }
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
    QStringList kinds{QStringLiteral("*.%1").arg(QLatin1String(doc::kPartExtension)), QStringLiteral("*.%1").arg(QLatin1String(kAssemblyExtension))};
    for (const auto& reader : partReaders()) {
        kinds << QStringLiteral("*.%1").arg(reader->extension);
    }
    QDirIterator it(folder, kinds, QDir::Files, QDirIterator::Subdirectories);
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
// is gone or is no direction. `step`: it is an exploded view's step.
std::optional<gp_Ax1> patternAxis(const AssemblyModel& model, const ComponentPattern& p, QString& why, bool step = false) {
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
            why = step ? QObject::tr("A step goes along a straight edge, an axis or a flat face's normal.")
                       : QObject::tr("A linear pattern goes along a straight edge, an axis or a flat face's normal.");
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
    std::set<QString> names;
    for (const Component& c : model.components) {
        names.insert(c.name);
    }
    for (size_t index = 0; index < model.patterns.size(); ++index) {
        ComponentPattern& p = model.patterns[index];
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
            // A second pattern of the same component says which one it is in its copies' names: a name is for one
            // component. The first one's stay as they were, also while it is suppressed.
            const bool another = std::any_of(model.patterns.begin(), model.patterns.begin() + static_cast<std::ptrdiff_t>(index), [&](const ComponentPattern& q) {
                return (q.kind == ComponentPattern::Kind::Mirror) == (p.kind == ComponentPattern::Kind::Mirror) && std::ranges::find(q.seeds, id) != q.seeds.end();
            });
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
                if (p.skips(seed.id, k)) {
                    continue;
                }
                Component c = seed;
                c.id = QUuid::createUuidV5(p.id, seed.id.toByteArray() + QByteArray::number(k));
                c.name = p.kind == ComponentPattern::Kind::Mirror ? QStringLiteral("%1 (mirrored)").arg(seed.name)
                                                                 : QStringLiteral("%1 #%2").arg(seed.name).arg(k + 1);
                if (another) {
                    c.name += QStringLiteral(" (%1)").arg(p.name);
                }
                const QString name = c.name;
                for (int again = 2; !names.insert(c.name).second; ++again) {
                    c.name = QStringLiteral("%1 (%2)").arg(name).arg(again);
                }
                c.fixed = true;
                c.freedom = 0;
                c.pattern = p.id;
                c.seed = seed.id;
                c.copy = k;
                c.hidden = p.hides(seed, k);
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
        if (seed->flexible && c.part != seed->part) { // its parts have moved
            c.part = seed->part;
            c.assembly = seed->assembly;
            c.inside = seed->inside;
            moved = true;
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
    std::vector<doc::ExternalReference::Step> inside;

    Placement current(const AssemblyModel& model) const {
        auto* c = model.component(source);
        auto relative = relativePlacement(*model.component(owner), *c);
        for (const auto& step : inside) {
            c = c->assembly ? c->assembly->component(step.component) : nullptr;
            if (!c) break;
            relative = relative * c->placement.trsf();
        }
        return Placement::of(relative);
    }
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
                auto& place = out.emplace_back(InContext{c.id, source->id, {}, ref.inside});
                place.seen = place.current(model);
            }
        }
    }
    return out;
}

// Whether a part follows another component here, be that component still there or not.
bool followsAny(const AssemblyModel& model) {
    return std::ranges::any_of(model.components, [&model](const Component& c) {
        return c.part && !c.isCopy() && std::ranges::any_of(c.part->external, [&](const doc::ExternalReference& ref) {
            return ref.assembly == model.fileId && ref.owner == c.id && !ref.frozen;
        });
    });
}

// The owners that do not sit on their sources as they did.
std::vector<QUuid> movedInContext(const AssemblyModel& model, const std::vector<InContext>& sat) {
    std::vector<QUuid> out;
    for (const InContext& i : sat) {
        if (!samePlace(i.seen, i.current(model)) &&
            std::ranges::find(out, i.owner) == out.end()) {
            out.push_back(i.owner);
        }
    }
    return out;
}

// What is wrong with a file that did open: features and equations of a part, components of an assembly.
QString problemsIn(const PartCache::Entry& entry) {
    QStringList all;
    if (entry.assembly) {
        for (const Component& c : entry.assembly->components) {
            if (!c.suppressed && (c.state != ComponentState::Ok || !c.message.isEmpty())) {
                all << c.name + QStringLiteral(": ") + c.message;
            }
        }
    } else if (entry.part) {
        all = doc::partProblems(*entry.part);
    }
    if (all.isEmpty()) {
        return {};
    }
    const QString first = all.front();
    return all.size() == 1 ? QObject::tr("In the file: %1").arg(first)
                           : QObject::tr("In the file: %1 (and %n more)", nullptr, static_cast<int>(all.size()) - 1).arg(first);
}

} // namespace

void rebuild(AssemblyModel& model, PartCache& cache, const QString& folder, const QString& file) {
    const auto started = std::chrono::steady_clock::now();
    const PartCache::Opening opening(cache, file);
    std::erase_if(model.components, [](const Component& c) { return c.isCopy(); }); // made again below
    std::optional<std::map<QUuid, QStringList>> byId; // searched once, when a file is missing
    // Each file is looked at once, however many components use it.
    struct Seen {
        const PartCache::Entry* entry = nullptr;
        QString problem; // that it opened with
    };
    std::map<std::pair<QString, QString>, Seen> seen;
    std::map<QString, bool> there;
    const auto exists = [&there](const QString& path) {
        const auto [it, fresh] = there.try_emplace(path);
        if (fresh) {
            it->second = QFileInfo::exists(path);
        }
        return it->second;
    };
    for (Component& c : model.components) {
        const auto flexed = c.flexible ? std::pair(c.part, c.assembly) : decltype(std::pair(c.part, c.assembly)){};
        const auto from = c.rigid;
        c.part.reset();
        c.opened.reset();
        c.assembly.reset();
        c.rigid.reset();
        c.state = ComponentState::Ok;
        c.message.clear();
        if (c.suppressed) {
            continue;
        }
        if (!exists(c.file) && !c.fileId.isNull() && !folder.isEmpty()) {
            if (!byId) {
                byId = partFilesIn(folder);
            }
            QString note;
            if (const QString now = movedFile(*byId, c.fileId, c.file, note); !now.isEmpty()) {
                spdlog::info("assembly: {} moved to {}", c.file.toStdString(), now.toStdString());
                c.file = now;
                c.instead = note;
            }
        }
        if (!exists(c.file)) {
            c.state = ComponentState::Missing;
            c.message = QObject::tr("%1 is not there any more.").arg(QDir::toNativeSeparators(c.file));
            continue;
        }
        const auto [known, fresh] = seen.try_emplace({c.file, c.configuration});
        if (fresh) {
            known->second.entry = &cache.get(c.file, c.configuration);
            known->second.problem = problemsIn(*known->second.entry);
        }
        const PartCache::Entry& entry = *known->second.entry;
        if (!entry.part) {
            c.state = ComponentState::Failed;
            c.message = entry.error;
            continue;
        }
        c.part = c.opened = entry.part;
        c.assembly = entry.assembly;
        if (!c.flexible || !entry.assembly) {
            c.flexible = false;
            c.inside.clear();
        } else {
            c.rigid = entry.assembly;
            if (from == c.rigid && flexed.first) { // as it was: nothing made of it has to be made again
                std::tie(c.part, c.assembly) = flexed;
            }
            flex(c);
        }
        c.message = c.instead.isEmpty() || known->second.problem.isEmpty()
                        ? c.instead + known->second.problem
                        : c.instead + QLatin1Char(' ') + known->second.problem;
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
        if (!followsAny(model) || !refreshReferences(model)) {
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
    // Of a flexible sub-assembly `index` has what is fixed in it, as one part; this the others.
    std::map<QUuid, std::map<QUuid, int>> inside; // component id -> its component's id -> part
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
        if (!c.flexible || !c.assembly) {
            continue;
        }
        for (const Component& inner : c.assembly->components) {
            if (!floats(*c.assembly, inner)) {
                continue;
            }
            const Extent e = extentOf(*inner.part);
            solver::Part own;
            own.pose = poseOf(Placement::of(c.placement.trsf() * inner.placement.trsf()));
            own.pivot = e.middle;
            own.size = e.size;
            out.inside[c.id][inner.id] = static_cast<int>(out.parts.size());
            out.parts.push_back(own);
        }
    }
    return out;
}

// What side `k` of a mate holds on to, from the coordinates of the part it was found in to those `at` puts them in.
void bring(solver::Mate& mate, size_t k, const solver::Pose& at) {
    solver::Primitive& g = mate.geometry[k];
    g.point = at.point(g.point);
    g.direction = at.direction(g.direction);
    g.xAxis = at.direction(g.xAxis);
    g.end = at.point(g.end);
    if (g.profile) {
        auto profile = std::make_shared<solver::Profile>(*g.profile);
        profile->origin = at.point(profile->origin);
        for (Vec3* d : {&profile->direction, &profile->x, &profile->y}) {
            *d = at.direction(*d);
        }
        g.profile = std::move(profile);
    }
    mate.across[k] = at.direction(mate.across[k]);
    for (Vec3& p : k == 0 ? mate.lockFirst : mate.lockSecond) {
        p = at.point(p);
    }
}

// The solver's form of `m`; nullopt (with m's state and message saying why) when it cannot take part.
std::optional<solver::Mate> solverMate(const AssemblyModel& model, const SolverParts& in, Mate& m) {
    setState(m, MateState::Ok, {});
    if (m.suppressed) {
        m.state = MateState::Suppressed;
        return std::nullopt;
    }
    if (!m.contacts.empty()) {
        if (const auto problem = plugProblem(model, m); !problem.isEmpty()) {
            setState(m, MateState::Broken, problem);
            return std::nullopt;
        }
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
    std::array<std::optional<std::pair<int, solver::Pose>>, 2> inner; // on a part of a flexible sub-assembly: which, and how it gets there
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
        if (c && c->flexible && c->rigid) {
            // Found in the sub-assembly as its file has it, which stays the same while its parts move.
            parts[k] = c->opened;
            const Component* now = innerOf(*c, ref);
            const Component* then = now ? c->rigid->component(now->id) : nullptr;
            if (then) {
                const auto own = in.inside.find(c->id);
                const auto part = own != in.inside.end() ? own->second.find(now->id) : decltype(own->second.find(now->id)){};
                const bool moves = own != in.inside.end() && part != own->second.end();
                const gp_Trsf back = then->placement.trsf().Inverted();
                inner[k] = {moves ? part->second : s.parts[k], poseOf(Placement::of(moves ? back : now->placement.trsf() * back))};
            }
        }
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
    if ((inner[0] ? inner[0]->first : s.parts[0]) == (inner[1] ? inner[1]->first : s.parts[1])) {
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
    for (size_t k = 0; k < 2; ++k) {
        if (inner[k]) {
            s.parts[k] = inner[k]->first;
            bring(s, k, inner[k]->second);
        }
    }
    return s;
}

// The mates inside the flexible sub-assemblies, for the solver; `names` for telling of them.
std::vector<solver::Mate> innerMates(AssemblyModel& model, const SolverParts& in, QStringList& names) {
    std::vector<solver::Mate> out;
    for (Component& c : model.components) {
        const auto own = in.inside.find(c.id);
        if (own == in.inside.end()) {
            continue;
        }
        const auto inner = std::make_shared<AssemblyModel>(*c.assembly); // keeps what the mates were found to be
        // A flexible sub-assembly in it moves as one here: only the parts one level down do on their own.
        AssemblyModel lumps = *inner;
        for (Component& i : lumps.components) {
            i.flexible = false;
        }
        const SolverParts alone = solverParts(lumps);
        std::vector<const Component*> of(alone.parts.size(), nullptr);
        for (const Component& i : lumps.components) {
            if (const auto at = alone.index.find(i.id); at != alone.index.end()) {
                of[static_cast<size_t>(at->second)] = &i;
            }
        }
        const int frame = in.index.at(c.id);
        for (Mate& m : inner->mates) {
            const Mate* then = c.rigid->mate(m.id);
            if (!then || (then->state != MateState::Ok && then->state != MateState::Redundant)) {
                continue; // it does not hold in its own file either
            }
            std::optional<solver::Mate> s = solverMate(lumps, alone, m);
            if (!s) {
                continue;
            }
            for (size_t k = 0; k < 2; ++k) {
                const Component* on = s->parts[k] < 0 ? nullptr : of[static_cast<size_t>(s->parts[k])];
                const auto moves = on ? own->second.find(on->id) : own->second.end();
                if (moves != own->second.end()) {
                    s->parts[k] = moves->second;
                } else {
                    s->parts[k] = frame;
                    if (on) {
                        bring(*s, k, poseOf(on->placement));
                    }
                }
            }
            if (s->parts[0] != s->parts[1]) {
                out.push_back(*s);
                names << c.name + QLatin1Char('/') + m.name;
            }
        }
        c.assembly = inner;
    }
    return out;
}

} // namespace

void orient(const AssemblyModel& model, Mate& mate, std::optional<bool> flip) {
    const SolverParts in = solverParts(model);
    if (mate.refs[0].datum.element == "frame" && mate.refs[1].datum.element == "frame") {
        mate.alignment = Alignment::Aligned;
        return;
    }
    Mate probe = mate;
    if (const std::optional<solver::Mate> s = solverMate(model, in, probe)) {
        const solver::Orientation o = solver::closestOrientation(*s, in.parts, flip);
        mate.alignment = o.alignment;
        mate.flip = o.flip;
    }
}

solver::Matters whatMatters(const AssemblyModel& model, const Mate& mate) {
    const SolverParts in = solverParts(model);
    Mate probe = mate;
    const std::optional<solver::Mate> s = solverMate(model, in, probe);
    return s ? solver::whatMatters(*s) : solver::Matters{true, true};
}

static solver::Result solveOnce(AssemblyModel& model, const std::optional<Drag>& drag);

namespace {

bool couples(const Mate& m) {
    return (m.type == MateType::Gear || m.type == MateType::RackPinion || m.type == MateType::Screw) && m.state == MateState::Ok;
}

// Gears in a ring turn only when each can turn against its neighbours: three in a ring cannot, nor two that
// two mates join at different ratios. Every mate holds then, and nothing moves: said on those mates.
void tellOfLockedGears(AssemblyModel& model) {
    std::map<QUuid, QUuid> parent; // the parts that couplings join; null: what cannot move
    const std::function<QUuid(const QUuid&)> root = [&](const QUuid& id) {
        const auto it = parent.find(id);
        return it == parent.end() || it->second == id ? id : it->second = root(it->second);
    };
    const auto sideOf = [&model](const MateRef& r) {
        const Component* c = model.component(r.component);
        return c && !c->fixed && !c->isCopy() ? c->id : QUuid();
    };
    bool ring = false;
    for (const Mate& m : model.mates) {
        if (couples(m)) {
            const QUuid a = root(sideOf(m.refs[0])), b = root(sideOf(m.refs[1]));
            ring = ring || a == b;
            parent[a] = b;
            parent.try_emplace(b, b);
        }
    }
    if (!ring) {
        return;
    }
    AssemblyModel loose = model;
    for (Mate& m : loose.mates) {
        m.suppressed = m.suppressed || couples(m);
    }
    solveOnce(loose, std::nullopt);
    std::map<QUuid, std::vector<Mate*>> rings;
    for (Mate& m : model.mates) {
        if (couples(m)) {
            rings[root(sideOf(m.refs[0]))].push_back(&m);
        }
    }
    for (const auto& [id, mates] : rings) {
        std::set<QUuid> wheels;
        for (const Mate* m : mates) {
            wheels.insert({sideOf(m->refs[0]), sideOf(m->refs[1])});
        }
        // Each has lost a way to move, though nothing outside the ring holds it.
        if (mates.size() < wheels.size() || std::ranges::any_of(wheels, [&](const QUuid& w) {
                const Component *now = model.component(w), *was = loose.component(w);
                return !now || !was || was->freedom == 0 || now->freedom >= was->freedom;
            })) {
            continue;
        }
        QStringList names;
        for (const Mate* m : mates) {
            names << m->name;
        }
        for (Mate* m : mates) {
            m->message = QObject::tr("%1 lock each other: nothing they join can turn. In a ring of gears each has to turn against "
                                     "its neighbours, at ratios that agree all the way round.")
                             .arg(names.join(QStringLiteral(", ")));
            m->warning = true;
        }
    }
}

} // namespace

Drag gripOn(const AssemblyModel& model, const QUuid& component, const gp_Pnt& local, bool shown) {
    Drag d{component, local, {}, std::nullopt, {}, {}};
    if (const Component* c = model.component(component); c && c->flexible && c->assembly) {
        if (const Component* inner = (shown && c->apart ? c->apart->assembly : c->assembly)->component(innerAt(*c, local, shown))) {
            d.inside = inner->id;
            d.local.Transform((shown && c->apart ? inner->shown() : inner->placement.trsf()).Inverted());
        }
    }
    return d;
}

Drag gripInside(const AssemblyModel& model, const QUuid& component, const QUuid& inner, const gp_Pnt& local) {
    Drag d{component, local, {}, std::nullopt, {}, {}};
    if (const Component* c = model.component(component); c && c->flexible && c->assembly) {
        if (const Component* held = c->assembly->component(inner)) {
            d.inside = inner;
            d.local.Transform(held->placement.trsf().Inverted());
        }
    }
    return d;
}

int freedomOf(const AssemblyModel& model, const Drag& grip) {
    const Component* c = model.component(grip.component);
    if (!c || grip.inside.isNull() || !c->assembly) {
        return !c || c->fixed ? 0 : c->freedom;
    }
    const Component* inner = c->assembly->component(grip.inside);
    return inner ? inner->freedom : 0;
}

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
    tellOfLockedGears(model);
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
        for (Component& c : model.components) {
            c.apart.reset();
        }
        return;
    }
    std::map<QUuid, std::map<QUuid, gp_Vec>> inside; // how far the steps move parts of sub-assemblies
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
        const std::optional<gp_Ax1> axis = patternAxis(model, along, why, true);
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
        for (const auto& [id, part] : s.inside) {
            const Component* c = model.component(id);
            if (!c || c->suppressed) {
                continue;
            }
            const Component* inner = c->assembly ? c->assembly->component(part) : nullptr;
            if (!inner) {
                problems << QObject::tr("Step %1: a part it moves is not in %2 any more.").arg(i + 1).arg(c->name);
                continue;
            }
            gp_Vec& way = inside[id][part];
            if (v->lines && !c->hidden && !inner->hidden && inner->part && s.distance != 0.0) {
                Component alone = *inner;
                alone.exploded = gp_Vec();
                const gp_Pnt at = middleOf(alone).Transformed(c->shown()).Translated(way);
                model.explodeLines.push_back({at, at.Translated(move), c->id});
            }
            way += move;
        }
    }
    for (Component& c : model.components) {
        const auto it = inside.find(c.id);
        pullApart(c, it == inside.end() ? std::map<QUuid, gp_Vec>() : it->second);
    }
    v->message = problems.join(QLatin1Char('\n'));
}

static solver::Result solveOnce(AssemblyModel& model, const std::optional<Drag>& drag) {
    const SolverParts in = solverParts(model);
    // Those inside flexible sub-assemblies first: where not all can hold, it is the ones out here that do not.
    QStringList names;
    std::vector<solver::Mate> mates = innerMates(model, in, names);
    std::vector<Mate*> solved(mates.size(), nullptr); // the model's mate for each solver mate
    for (Mate& m : model.mates) {
        if (std::optional<solver::Mate> s = solverMate(model, in, m)) {
            mates.push_back(*s);
            solved.push_back(&m);
            names << m.name;
        }
    }

    std::optional<solver::Target> target;
    if (drag) {
        const auto own = in.inside.find(drag->component);
        const auto part = own != in.inside.end() ? own->second.find(drag->inside) : std::map<QUuid, int>::const_iterator{};
        const bool inside = own != in.inside.end() && part != own->second.end();
        if (const auto it = in.index.find(drag->component); it != in.index.end() && (inside || drag->inside.isNull())) {
            target = solver::Target{inside ? part->second : it->second, vec(drag->local.XYZ()), vec(drag->world.XYZ()),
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
        if (const auto own = in.inside.find(c.id); own != in.inside.end()) {
            const gp_Trsf back = c.placement.trsf().Inverted();
            for (const auto& [id, part] : own->second) {
                const Placement at = Placement::of(back * placementOf(result.poses[static_cast<size_t>(part)]).trsf());
                const auto [was, fresh] = c.inside.try_emplace(id, at);
                if (!fresh && !samePlace(was->second, at)) {
                    was->second = at;
                }
            }
            flex(c);
            const auto now = std::make_shared<AssemblyModel>(*c.assembly);
            for (const auto& [id, part] : own->second) {
                Component& inner = *now->component(id);
                inner.freedom = result.freedom[static_cast<size_t>(part)];
                inner.turned = gp_Vec(xyzOf(result.turned[static_cast<size_t>(part)]));
            }
            c.assembly = now;
        }
    }
    for (size_t k = 0; k < solved.size(); ++k) {
        if (!solved[k]) {
            continue;
        }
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
            QStringList others;
            for (const int j : result.with[k]) {
                others << names[j];
            }
            const auto stuck = [&model](const MateRef& r) {
                const Component* c = model.component(r.component);
                return !c || c->fixed || c->isCopy();
            };
            setState(m, MateState::Conflicting,
                     stuck(m.refs[0]) && stuck(m.refs[1]) ? QObject::tr("Neither side can move: float one of them first. Not applied.")
                     : solved.size() == 1                 ? QObject::tr("Its two sides cannot be brought together like this; not applied.")
                     : others.isEmpty()                   ? QObject::tr("Cannot hold together with the other mates; not applied.")
                                     : QObject::tr("Cannot hold together with %1; not applied.").arg(others.join(QStringLiteral(", "))));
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
