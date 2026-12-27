#include "assembly/Urdf.h"

#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "bl/Version.h"
#include "doc/Archive.h"
#include "doc/PartExchange.h"
#include "kernel/ShapeInfo.h"

#include <BRepBndLib.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Quaternion.hxx>

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>
#include <array>
#include <deque>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>

namespace bl::assembly {

namespace {

// "Bracket<1>" -> "Bracket_1": what URDF tools take as a name.
QString urdfName(const QString& text) {
    QString out;
    for (const QChar c : text) {
        const bool plain = c.unicode() < 128 && (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-'));
        if (plain) {
            out += c;
        } else if (!out.endsWith(QLatin1Char('_'))) {
            out += QLatin1Char('_');
        }
    }
    while (out.endsWith(QLatin1Char('_'))) {
        out.chop(1);
    }
    if (out.isEmpty() || out.front().isDigit()) {
        out.prepend(QStringLiteral("link_"));
    }
    return out;
}

// `name`, or with "_2", "_3", ... if it is taken; then it is taken.
QString unique(const QString& name, std::set<QString>& taken) {
    QString out = name;
    for (int i = 2; taken.contains(out.toLower()); ++i) {
        out = name + QStringLiteral("_%1").arg(i);
    }
    taken.insert(out.toLower());
    return out;
}

QString number(double v) {
    return QString::number(std::abs(v) < 1e-12 ? 0.0 : v, 'g', 10);
}
QString triple(double x, double y, double z) {
    return number(x) + QLatin1Char(' ') + number(y) + QLatin1Char(' ') + number(z);
}

struct Joint {
    enum class Kind { Fixed, Continuous, Revolute, Prismatic, Planar, Floating };
    Kind kind = Kind::Fixed;
    gp_Pnt origin; // where the child's link frame is, in its part's coordinates
    gp_Dir axis;   // in the same
    // From where it is now. Revolute: radians round `axis`; Prismatic: mm along it, infinite where nothing stops it.
    double lower = 0.0, upper = 0.0;
};

const char* typeName(Joint::Kind kind) {
    switch (kind) {
    case Joint::Kind::Fixed: return "fixed";
    case Joint::Kind::Continuous: return "continuous";
    case Joint::Kind::Revolute: return "revolute";
    case Joint::Kind::Prismatic: return "prismatic";
    case Joint::Kind::Planar: return "planar";
    case Joint::Kind::Floating: return "floating";
    }
    return "fixed";
}

bool holds(const Mate& m) {
    return !m.suppressed && m.state != MateState::Broken && m.state != MateState::Conflicting &&
           m.state != MateState::Unsupported && m.state != MateState::Suppressed;
}

gp_Dir dirOf(const solver::Vec3& v) { return gp_Dir(v.x(), v.y(), v.z()); }

constexpr double kFree = std::numeric_limits<double>::infinity();

struct Room {
    double lower = -kFree, upper = kFree;
    void stop(double at) { at > 0.0 ? upper = std::min(upper, at) : lower = std::max(lower, at); }
    void between(double a, double b) {
        lower = std::max(lower, std::min(a, b));
        upper = std::min(upper, std::max(a, b));
    }
};

// `pair` with its last component moved by `move` (in the assembly's coordinates).
AssemblyModel movedBy(const AssemblyModel& pair, const gp_Trsf& move) {
    AssemblyModel out = pair;
    Placement& p = out.components.back().placement;
    const gp_Trsf now = move * p.trsf();
    p.position = now.TranslationPart();
    p.rotation = now.GetRotation();
    return out;
}

// How far (mm) the child, the last of `pair`, can go along `axis` before the limits of a distance mate stop it.
Room slideRoom(AssemblyModel& pair, const gp_Dir& axis) {
    Room room;
    const auto at = [&](double s) {
        gp_Trsf move;
        move.SetTranslation(gp_Vec(axis) * s);
        return movedBy(pair, move);
    };
    for (size_t i = 0; i < pair.mates.size(); ++i) {
        Mate& m = pair.mates[i];
        if (!holds(m) || !m.limited || m.type != MateType::Distance) {
            continue;
        }
        const double low = std::min(m.minimum, m.maximum), high = std::max(m.minimum, m.maximum);
        const auto isPlane = [&](size_t side) {
            const Component* c = pair.component(m.refs[side].component);
            const MateGeometry& g = resolvedGeometry(m, side, c ? c->part : nullptr);
            return g.primitive && g.primitive->kind == solver::Primitive::Kind::Plane;
        };
        if (isPlane(0) || isPlane(1)) {
            // In step with the slide, on the side of the plane the mate keeps: where the mates put it at either end.
            const auto where = [&](double value) -> std::optional<double> {
                AssemblyModel trial = pair;
                for (Mate& other : trial.mates) {
                    if (other.limited && other.type == MateType::Distance) { // the others' stops are looked at by themselves
                        other.minimum = -1e7;
                        other.maximum = 1e7;
                    }
                }
                trial.mates[i].limited = false;
                trial.mates[i].value = value;
                solve(trial);
                if (!holds(trial.mates[i])) {
                    return std::nullopt;
                }
                return (trial.components.back().placement.position - pair.components.back().placement.position).Dot(axis.XYZ());
            };
            const auto a = where(low), b = where(high);
            if (a && b) {
                room.between(*a, *b);
            }
            continue;
        }
        // Between points and lines: the square of the distance is a parabola along the slide.
        constexpr double kStep = 100.0;
        const auto f0 = measured(pair, m), f1 = measured(at(kStep), m), f2 = measured(at(-kStep), m);
        if (!f0 || !f1 || !f2) {
            continue;
        }
        const double c = *f0 * *f0, a = (0.5 * (*f1 * *f1 + *f2 * *f2) - c) / (kStep * kStep), b = (*f1 * *f1 - *f2 * *f2) / (2 * kStep);
        if (a < 1e-9) {
            continue; // as far off all along
        }
        const auto roots = [&](double distance) -> std::optional<std::pair<double, double>> {
            const double under = b * b - 4 * a * (c - distance * distance);
            if (under < 0.0) {
                return std::nullopt;
            }
            return std::pair((-b - std::sqrt(under)) / (2 * a), (-b + std::sqrt(under)) / (2 * a));
        };
        if (const auto ends = roots(high)) {
            room.between(ends->first, ends->second);
        }
        if (const auto ends = low > 0.0 ? roots(low) : std::nullopt) {
            const bool before = 0.5 * (ends->first + ends->second) > 0.0; // it is on this side of the part too near
            room.stop(before ? std::max(ends->first, 1e-12) : std::min(ends->second, 0.0));
        }
    }
    room.lower = std::min(room.lower, 0.0); // it is there now
    room.upper = std::max(room.upper, 0.0);
    return room;
}

// How far (radians) the child can turn round `axis` (in the assembly's coordinates) before the limits of an angle mate
// stop it.
Room turnRoom(const AssemblyModel& pair, const gp_Ax1& axis) {
    Room room;
    for (const Mate& m : pair.mates) {
        if (!holds(m) || !m.limited || m.type != MateType::Angle) {
            continue;
        }
        const double low = std::min(m.minimum, m.maximum), high = std::max(m.minimum, m.maximum);
        // The cosine of the angle is a wave: three places tell all of it.
        std::array<double, 3> cosine{};
        bool known = true;
        for (int k = 0; k < 3; ++k) {
            gp_Trsf move;
            move.SetRotation(axis, k * std::numbers::pi / 2);
            const auto degrees = measured(movedBy(pair, move), m);
            known = known && degrees;
            cosine[static_cast<size_t>(k)] = std::cos(degrees.value_or(0.0) * std::numbers::pi / 180.0);
        }
        if (!known) {
            continue;
        }
        const double middle = 0.5 * (cosine[0] + cosine[2]), a = 0.5 * (cosine[0] - cosine[2]), b = cosine[1] - middle;
        const auto allowed = [&](double turn) {
            const double degrees = std::acos(std::clamp(middle + a * std::cos(turn) + b * std::sin(turn), -1.0, 1.0)) * 180.0 / std::numbers::pi;
            return degrees >= low - 1e-4 && degrees <= high + 1e-4;
        };
        for (const double way : {-1.0, 1.0}) {
            constexpr double kStep = std::numbers::pi / 720.0;
            for (int k = 1; k <= 1440; ++k) {
                if (allowed(way * k * kStep)) {
                    continue;
                }
                double in = (k - 1) * kStep, out = k * kStep;
                for (int half = 0; half < 40; ++half) {
                    const double mid = 0.5 * (in + out);
                    (allowed(way * mid) ? in : out) = mid;
                }
                way > 0.0 ? room.upper = std::min(room.upper, in) : room.lower = std::max(room.lower, -in);
                break;
            }
        }
    }
    return room;
}

// What the mates between `parent` (null: the assembly) and `child` leave the child free to do while
// the parent holds still.
Joint jointFor(const AssemblyModel& model, const Component* parent, const Component& child,
               const std::vector<size_t>& mates, QStringList& notes) {
    AssemblyModel pair;
    pair.units = model.units;
    if (parent) {
        Component p = *parent;
        p.fixed = true;
        pair.components.push_back(std::move(p));
    }
    Component c = child;
    c.fixed = false;
    pair.components.push_back(std::move(c));
    for (const size_t i : mates) {
        pair.mates.push_back(model.mates[i]);
    }
    solve(pair);
    const int freedom = pair.components.back().freedom;

    std::optional<gp_Ax1> axis; // of a concentric mate, in the child's coordinates
    std::vector<gp_Dir> normals; // of the child's planes the mates hold
    Mate* hinge = nullptr; // a hinge with limits between them
    for (Mate& m : pair.mates) {
        if (holds(m) && m.type == MateType::Hinge && m.limited) {
            hinge = &m;
        }
        if (!holds(m)) {
            continue;
        }
        for (size_t side = 0; side < 2; ++side) {
            if (m.refs[side].component != child.id) {
                continue;
            }
            const MateGeometry& g = resolvedGeometry(m, side, child.part);
            if (!g.primitive) {
                continue;
            }
            const solver::Primitive& p = *g.primitive;
            using Kind = solver::Primitive::Kind;
            if ((m.type == MateType::Concentric || m.type == MateType::Hinge || m.type == MateType::Screw) &&
                (p.kind == Kind::Cylinder || p.kind == Kind::Circle || p.kind == Kind::Cone || p.kind == Kind::Line)) {
                axis = gp_Ax1(gp_Pnt(p.point.x(), p.point.y(), p.point.z()), dirOf(p.direction));
            } else if (p.kind == Kind::Plane) {
                normals.push_back(dirOf(p.direction));
            }
        }
    }

    Joint j;
    if (freedom == 0) {
        return j;
    }
    if (freedom == 1 && axis) {
        const bool turningStopped = std::any_of(normals.begin(), normals.end(), [&](const gp_Dir& n) {
            return std::abs(n.Dot(axis->Direction())) < 1e-6;
        });
        j.kind = turningStopped ? Joint::Kind::Prismatic : Joint::Kind::Continuous;
        j.axis = axis->Direction();
        if (!turningStopped) {
            j.origin = axis->Location(); // a turn is about the link frame's origin
        }
        const gp_Ax1 inWorld = gp_Ax1(axis->Location(), axis->Direction()).Transformed(pair.components.back().placement.trsf());
        if (turningStopped) {
            const Room room = slideRoom(pair, inWorld.Direction());
            j.lower = room.lower;
            j.upper = room.upper;
            return j;
        }
        if (const Room room = turnRoom(pair, inWorld); !hinge && room.lower > -kFree && room.upper < kFree) {
            j.kind = Joint::Kind::Revolute;
            j.lower = room.lower;
            j.upper = room.upper;
        }
        if (hinge) {
            // The hinge counts its angle round its first side's axis: the child turning round its
            // own axis by a counts as +a (it is that side, its axis the other way) or -a.
            const std::optional<double> now = measured(pair, *hinge);
            const bool childFirst = hinge->refs[0].component == child.id;
            const Component* first = pair.component(hinge->refs[0].component);
            const MateGeometry& g = resolvedGeometry(*hinge, 0, first ? first->part : nullptr);
            const gp_Dir firstAxis = g.primitive ? dirOf(g.primitive->direction).Transformed(first ? first->placement.trsf() : gp_Trsf())
                                                 : j.axis;
            const gp_Dir childAxis = j.axis.Transformed(pair.components.back().placement.trsf());
            const double sign = childFirst ? -1.0 : (childAxis.Dot(firstAxis) > 0.0 ? 1.0 : -1.0);
            if (now && g.primitive) {
                const double a = sign * (hinge->minimum - *now) * std::numbers::pi / 180.0;
                const double b = sign * (hinge->maximum - *now) * std::numbers::pi / 180.0;
                j.kind = Joint::Kind::Revolute;
                j.lower = std::min(a, b);
                j.upper = std::max(a, b);
            }
        }
        return j;
    }
    if (freedom == 1) {
        for (size_t a = 0; a < normals.size(); ++a) {
            for (size_t b = a + 1; b < normals.size(); ++b) {
                if (!normals[a].IsParallel(normals[b], 1e-6)) {
                    j.kind = Joint::Kind::Prismatic;
                    j.axis = gp_Dir(normals[a].XYZ().Crossed(normals[b].XYZ()));
                    const Room room = slideRoom(pair, j.axis.Transformed(pair.components.back().placement.trsf()));
                    j.lower = room.lower;
                    j.upper = room.upper;
                    return j;
                }
            }
        }
    }
    if (freedom == 3 && !axis && !normals.empty() &&
        std::all_of(normals.begin(), normals.end(), [&](const gp_Dir& n) { return n.IsParallel(normals.front(), 1e-6); })) {
        j.kind = Joint::Kind::Planar;
        j.axis = normals.front();
        for (const Mate& m : pair.mates) {
            if (holds(m) && m.limited) {
                notes << QObject::tr("The limits of %1 are left out: a joint that slides both ways has none in this format.").arg(m.name);
            }
        }
        return j;
    }
    if (freedom == 6) {
        j.kind = Joint::Kind::Floating;
        return j;
    }
    notes << QObject::tr("%1: its mates leave %n degree(s) of freedom that URDF has no joint for; it is fixed where it is.",
                         nullptr, freedom)
                 .arg(child.name);
    return j;
}

struct Inertia {
    double mass = 0.0; // kg
    gp_Pnt centre;     // mm, part coordinates
    double tensor[3][3] = {}; // kg·m², about the centre
    double size = 0.0; // m: the diagonal of the part's box
};

Inertia inertiaOf(const doc::PartModel& part) {
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    Bnd_Box box;
    for (const doc::Body& b : part.bodies) {
        if (b.visible && !b.shape.IsNull()) {
            builder.Add(all, b.shape);
            BRepBndLib::Add(b.shape, box);
        }
    }
    const double density = part.material.isSet() ? part.material.density : 1.0;
    const kernel::MassProperties p = kernel::massProperties(all, density);
    Inertia out;
    out.mass = p.mass / 1000.0;
    out.centre = p.centre;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            out.tensor[r][c] = p.inertia[r][c] * 1e-9; // g·mm² -> kg·m²
        }
    }
    if (!box.IsVoid()) {
        out.size = std::sqrt(box.SquareExtent()) / 1000.0;
    }
    return out;
}

// A sub-assembly's is that of its parts, each of its own material. `weightless`: the files without one.
Inertia inertiaOf(const Component& component, QStringList& weightless) {
    if (!component.assembly) {
        if (!component.part->material.isSet()) {
            const QString file = QFileInfo(component.file).fileName();
            if (!weightless.contains(file)) {
                weightless << file;
            }
        }
        return inertiaOf(*component.part);
    }
    std::vector<std::pair<Inertia, gp_Trsf>> parts;
    Inertia out;
    gp_XYZ moment;
    for (const Component& c : component.assembly->components) {
        if (c.part && !c.suppressed && !c.hidden) {
            const auto& [one, at] = parts.emplace_back(inertiaOf(c, weightless), c.placement.trsf());
            out.mass += one.mass;
            moment += one.centre.Transformed(at).XYZ() * one.mass;
        }
    }
    if (out.mass > 0.0) {
        out.centre = gp_Pnt(moment / out.mass);
    }
    for (const auto& [one, at] : parts) {
        // Turned as the part is, and moved from its centre to that of all of it.
        const gp_XYZ d = (one.centre.Transformed(at).XYZ() - out.centre.XYZ()) / 1000.0;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                double turned = 0.0;
                for (int i = 0; i < 3; ++i) {
                    for (int j = 0; j < 3; ++j) {
                        turned += at.HVectorialPart().Value(r + 1, i + 1) * one.tensor[i][j] * at.HVectorialPart().Value(c + 1, j + 1);
                    }
                }
                out.tensor[r][c] += turned + one.mass * ((r == c ? d.SquareModulus() : 0.0) - d.Coord(r + 1) * d.Coord(c + 1));
            }
        }
    }
    Bnd_Box box;
    for (const doc::Body& b : component.part->bodies) {
        if (b.visible && !b.shape.IsNull()) {
            BRepBndLib::Add(b.shape, box);
        }
    }
    if (!box.IsVoid()) {
        out.size = std::sqrt(box.SquareExtent()) / 1000.0;
    }
    return out;
}

void writeOrigin(QXmlStreamWriter& xml, const gp_Trsf& t) {
    const gp_XYZ at = t.TranslationPart() / 1000.0;
    double roll = 0.0, pitch = 0.0, yaw = 0.0;
    t.GetRotation().GetEulerAngles(gp_Extrinsic_XYZ, roll, pitch, yaw);
    xml.writeEmptyElement(QStringLiteral("origin"));
    xml.writeAttribute(QStringLiteral("xyz"), triple(at.X(), at.Y(), at.Z()));
    xml.writeAttribute(QStringLiteral("rpy"), triple(roll, pitch, yaw));
}

} // namespace

UrdfResult exportUrdf(const AssemblyModel& model, const QString& name, const QString& path, const kernel::ExportOptions& options) {
    UrdfResult out;
    std::vector<const Component*> parts;
    std::map<QUuid, int> index;
    int hidden = 0;
    for (const Component& c : model.components) {
        if (c.suppressed || !c.part || c.state != ComponentState::Ok) {
            continue;
        }
        if (c.hidden) {
            ++hidden;
            continue;
        }
        index[c.id] = static_cast<int>(parts.size());
        parts.push_back(&c);
    }
    if (parts.empty()) {
        out.error = QObject::tr("The assembly has no visible components to export.");
        return out;
    }
    if (hidden > 0) {
        out.notes << QObject::tr("%n hidden component(s) left out.", nullptr, hidden);
    }

    // Which components the mates join; -1 is the assembly itself.
    std::map<std::pair<int, int>, std::vector<size_t>> joined;
    for (size_t i = 0; i < model.mates.size(); ++i) {
        const Mate& m = model.mates[i];
        if (!holds(m)) {
            continue;
        }
        std::array<int, 2> ends{};
        bool known = true;
        for (size_t side = 0; side < 2; ++side) {
            const QUuid& id = m.refs[side].component;
            const auto it = index.find(id);
            known = known && (id.isNull() || it != index.end());
            ends[side] = id.isNull() || it == index.end() ? -1 : it->second;
        }
        if (known && ends[0] != ends[1]) {
            joined[{std::min(ends[0], ends[1]), std::max(ends[0], ends[1])}].push_back(i);
        }
    }

    // The tree: from the assembly through fixed components, then along the mates; components no
    // mate holds float.
    const size_t n = parts.size();
    std::vector<int> parentOf(n, -2); // -2: not reached yet
    std::vector<Joint> joints(n);
    std::set<std::pair<int, int>> used;
    std::deque<int> queue;
    const auto hang = [&](int from) {
        for (const auto& [ends, mates] : joined) {
            const int other = ends.first == from ? ends.second : ends.second == from ? ends.first : -2;
            if (other < 0 || parentOf[static_cast<size_t>(other)] != -2) {
                continue;
            }
            const size_t o = static_cast<size_t>(other);
            parentOf[o] = from;
            joints[o] = jointFor(model, from < 0 ? nullptr : parts[static_cast<size_t>(from)], *parts[o], mates, out.notes);
            used.insert(ends);
            queue.push_back(other);
        }
    };
    for (size_t i = 0; i < n; ++i) {
        if (parts[i]->fixed) {
            parentOf[i] = -1;
            queue.push_back(static_cast<int>(i));
        }
    }
    hang(-1);
    for (size_t root = 0;; ++root) {
        while (!queue.empty()) {
            const int next = queue.front();
            queue.pop_front();
            hang(next);
        }
        while (root < n && parentOf[root] != -2) {
            ++root;
        }
        if (root == n) {
            break;
        }
        parentOf[root] = -1; // held by nothing
        joints[root].kind = Joint::Kind::Floating;
        queue.push_back(static_cast<int>(root));
    }
    for (const auto& [ends, mates] : joined) {
        const bool fixedBoth = (ends.first < 0 || parts[static_cast<size_t>(ends.first)]->fixed) &&
                               parts[static_cast<size_t>(ends.second)]->fixed;
        if (!used.contains(ends) && !fixedBoth) {
            QStringList names;
            for (const size_t i : mates) {
                names << model.mates[i].name;
            }
            out.notes << QObject::tr("Left out, as they would close a loop: %1.").arg(names.join(QStringLiteral(", ")));
        }
    }

    // Names, meshes and masses.
    const QFileInfo info(path);
    const QString meshFolder = info.completeBaseName() + QStringLiteral("_meshes");
    const QDir folder = info.absoluteDir();
    if (!folder.mkpath(meshFolder)) {
        out.error = QObject::tr("Cannot make the folder %1.").arg(QDir::toNativeSeparators(folder.filePath(meshFolder)));
        return out;
    }
    std::set<QString> linkNames{QStringLiteral("base_link")}, meshNames;
    std::vector<QString> links(n);
    struct PartData {
        QString mesh; // empty: nothing to see
        Inertia inertia;
    };
    std::map<const doc::PartModel*, PartData> partData;
    QStringList weightless;
    for (size_t i = 0; i < n; ++i) {
        const Component& c = *parts[i];
        links[i] = unique(urdfName(c.name), linkNames);
        const auto [it, fresh] = partData.try_emplace(c.part.get());
        if (!fresh) {
            continue;
        }
        it->second.inertia = inertiaOf(c, weightless);
        const std::vector<kernel::ExportBody> bodies = doc::exportBodiesOf(*c.part, true);
        if (bodies.empty()) {
            continue;
        }
        const QString file = unique(urdfName(QFileInfo(c.file).completeBaseName()), meshNames) + QStringLiteral(".stl");
        const kernel::ExportResult r =
            kernel::exportBodies(bodies, folder.filePath(meshFolder + QLatin1Char('/') + file).toStdWString(), kernel::ExportFormat::Stl, options);
        if (!r.ok) {
            out.error = QObject::tr("%1: %2").arg(file, QString::fromStdString(r.error));
            return out;
        }
        it->second.mesh = meshFolder + QLatin1Char('/') + file;
    }

    for (const QString& file : weightless) {
        out.notes << QObject::tr("%1 has no material: weighed as 1 g/cm³.").arg(file);
    }

    // Each link's frame: its component's placement, moved to the turning axis of its joint.
    std::vector<gp_Trsf> frames(n);
    for (size_t i = 0; i < n; ++i) {
        gp_Trsf shift;
        shift.SetTranslation(gp_Vec(joints[i].origin.XYZ()));
        frames[i] = parts[i]->placement.trsf() * shift;
    }

    QByteArray bytes;
    QXmlStreamWriter xml(&bytes);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(2);
    xml.writeStartDocument();
    static const QRegularExpression dashes(QStringLiteral("-(?=-)")); // two in a row end a comment
    xml.writeComment(QStringLiteral(" Written by BrokenLiquid %1 from %2. Lengths in metres, masses in kilograms. ")
                         .arg(QLatin1String(kVersion), QString(name).replace(dashes, QStringLiteral("- "))));
    xml.writeStartElement(QStringLiteral("robot"));
    xml.writeAttribute(QStringLiteral("name"), urdfName(name));
    xml.writeEmptyElement(QStringLiteral("link"));
    xml.writeAttribute(QStringLiteral("name"), QStringLiteral("base_link"));
    for (size_t i = 0; i < n; ++i) {
        const PartData& data = partData.at(parts[i]->part.get());
        const gp_XYZ offset = joints[i].origin.XYZ();
        xml.writeStartElement(QStringLiteral("link"));
        xml.writeAttribute(QStringLiteral("name"), links[i]);
        if (data.inertia.mass > 0.0) {
            const gp_XYZ centre = (data.inertia.centre.XYZ() - offset) / 1000.0;
            const auto& t = data.inertia.tensor;
            xml.writeStartElement(QStringLiteral("inertial"));
            xml.writeEmptyElement(QStringLiteral("origin"));
            xml.writeAttribute(QStringLiteral("xyz"), triple(centre.X(), centre.Y(), centre.Z()));
            xml.writeAttribute(QStringLiteral("rpy"), QStringLiteral("0 0 0"));
            xml.writeEmptyElement(QStringLiteral("mass"));
            xml.writeAttribute(QStringLiteral("value"), number(data.inertia.mass));
            xml.writeEmptyElement(QStringLiteral("inertia"));
            xml.writeAttribute(QStringLiteral("ixx"), number(t[0][0]));
            xml.writeAttribute(QStringLiteral("ixy"), number(t[0][1]));
            xml.writeAttribute(QStringLiteral("ixz"), number(t[0][2]));
            xml.writeAttribute(QStringLiteral("iyy"), number(t[1][1]));
            xml.writeAttribute(QStringLiteral("iyz"), number(t[1][2]));
            xml.writeAttribute(QStringLiteral("izz"), number(t[2][2]));
            xml.writeEndElement();
        }
        if (!data.mesh.isEmpty()) {
            for (const QString element : {QStringLiteral("visual"), QStringLiteral("collision")}) {
                xml.writeStartElement(element);
                xml.writeEmptyElement(QStringLiteral("origin"));
                xml.writeAttribute(QStringLiteral("xyz"), triple(-offset.X() / 1000.0, -offset.Y() / 1000.0, -offset.Z() / 1000.0));
                xml.writeAttribute(QStringLiteral("rpy"), QStringLiteral("0 0 0"));
                xml.writeStartElement(QStringLiteral("geometry"));
                xml.writeEmptyElement(QStringLiteral("mesh"));
                xml.writeAttribute(QStringLiteral("filename"), data.mesh);
                xml.writeAttribute(QStringLiteral("scale"), QStringLiteral("0.001 0.001 0.001"));
                xml.writeEndElement();
                xml.writeEndElement();
            }
        }
        xml.writeEndElement();
    }
    for (size_t i = 0; i < n; ++i) {
        const Joint& j = joints[i];
        const int parent = parentOf[i];
        const QString parentLink = parent < 0 ? QStringLiteral("base_link") : links[static_cast<size_t>(parent)];
        const gp_Trsf parentFrame = parent < 0 ? gp_Trsf() : frames[static_cast<size_t>(parent)];
        xml.writeStartElement(QStringLiteral("joint"));
        xml.writeAttribute(QStringLiteral("name"), parentLink + QStringLiteral("_to_") + links[i]);
        xml.writeAttribute(QStringLiteral("type"), QLatin1String(typeName(j.kind)));
        xml.writeEmptyElement(QStringLiteral("parent"));
        xml.writeAttribute(QStringLiteral("link"), parentLink);
        xml.writeEmptyElement(QStringLiteral("child"));
        xml.writeAttribute(QStringLiteral("link"), links[i]);
        writeOrigin(xml, parentFrame.Inverted() * frames[i]);
        if (j.kind == Joint::Kind::Continuous || j.kind == Joint::Kind::Revolute || j.kind == Joint::Kind::Prismatic ||
            j.kind == Joint::Kind::Planar) {
            xml.writeEmptyElement(QStringLiteral("axis"));
            xml.writeAttribute(QStringLiteral("xyz"), triple(j.axis.X(), j.axis.Y(), j.axis.Z()));
        }
        if (j.kind == Joint::Kind::Revolute) {
            xml.writeEmptyElement(QStringLiteral("limit"));
            xml.writeAttribute(QStringLiteral("lower"), number(j.lower));
            xml.writeAttribute(QStringLiteral("upper"), number(j.upper));
            xml.writeAttribute(QStringLiteral("effort"), QStringLiteral("100"));
            xml.writeAttribute(QStringLiteral("velocity"), QStringLiteral("1"));
        }
        if (j.kind == Joint::Kind::Prismatic) {
            const double reach = partData.at(parts[i]->part.get()).inertia.size;
            const bool below = j.lower > -kFree, above = j.upper < kFree;
            if (!below || !above) {
                xml.writeComment(QStringLiteral(" The assembly does not limit this slide: set lower and upper. "));
                out.notes << QObject::tr("%1 slides without limits, which this format needs: it is given %2 mm each way. Give a distance "
                                         "mate limits, or set them in the file.")
                                 .arg(parts[i]->name)
                                 .arg(reach * 1000.0, 0, 'f', 1);
            }
            xml.writeEmptyElement(QStringLiteral("limit"));
            xml.writeAttribute(QStringLiteral("lower"), number(below ? j.lower / 1000.0 : -reach));
            xml.writeAttribute(QStringLiteral("upper"), number(above ? j.upper / 1000.0 : reach));
            xml.writeAttribute(QStringLiteral("effort"), QStringLiteral("100"));
            xml.writeAttribute(QStringLiteral("velocity"), QStringLiteral("1"));
        }
        xml.writeEndElement();
        ++out.joints;
        out.moving += j.kind == Joint::Kind::Fixed ? 0 : 1;
    }
    xml.writeEndElement();
    xml.writeEndDocument();
    if (!doc::writeFileSafely(path, bytes, &out.error)) {
        return out;
    }
    out.links = static_cast<int>(n) + 1;
    out.ok = true;
    return out;
}

} // namespace bl::assembly
