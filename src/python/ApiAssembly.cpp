#include "python/Api.h"
#include "python/ApiContext.h"
#include "python/ApiBoardShape.h"

#include "exchange/Share.h"

#include "assembly/AssemblyExchange.h"
#include "assembly/AssemblyFile.h"
#include "assembly/Bom.h"
#include "assembly/CableMotion.h"
#include "assembly/Context.h"
#include "assembly/Interference.h"
#include "assembly/Mass.h"
#include "assembly/MateGeometry.h"
#include "assembly/Plug.h"
#include "assembly/Motion.h"
#include "assembly/StandardParts.h"
#include "board/FinishedBoard.h"
#include "doc/Fitting.h"
#include "assembly/SubAssembly.h"
#include "assembly/Urdf.h"
#include "doc/Configurations.h"
#include "doc/PartExchange.h"
#include "kernel/Export.h"
#include "kernel/ShapeInfo.h"
#include "kernel/StepAssembly.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>

namespace bl::python {
namespace {

using namespace py::literals;

struct PyComponent {
    PyAssembly assembly;
    QUuid id;

    const assembly::Component& get() const {
        const assembly::Component* c = assembly.assembly().model().component(id);
        if (!c) {
            throw Error("The component has been deleted.");
        }
        return *c;
    }
    const doc::PartModel& part() const {
        const assembly::Component& c = get();
        if (!c.part) {
            fail(QStringLiteral("%1: %2").arg(c.name, c.message));
        }
        return *c.part;
    }
};

struct PyMate {
    PyAssembly assembly;
    QUuid id;

    const assembly::Mate& get() const {
        const assembly::Mate* m = assembly.assembly().model().mate(id);
        if (!m) {
            throw Error("The mate has been deleted.");
        }
        return *m;
    }
};

struct PyPattern {
    PyAssembly assembly;
    QUuid id;

    const assembly::ComponentPattern& get() const {
        const assembly::ComponentPattern* p = assembly.assembly().model().pattern(id);
        if (!p) {
            throw Error("The pattern has been deleted.");
        }
        return *p;
    }
};

// One side of a mate that is a plane or the origin: component.plane("Front"), assembly.origin ...
struct PySide {
    PyAssembly assembly;
    assembly::MateRef ref;
};

// `accept` looks at the result: an error it raises leaves everything as it was, with nothing to redo.
void change(const PyAssembly& a, const QString& what, const std::function<void(assembly::AssemblyModel&)>& edit,
            const std::function<void(const assembly::AssemblyModel&)>& accept = {}) {
    a.assembly().transact(
        what,
        [&edit](assembly::AssemblyModel& m) {
            edit(m);
            return true;
        },
        [&accept](const assembly::AssemblyModel& m) {
            if (accept) {
                accept(m);
            }
            return true;
        });
}

// Copies are made again from their pattern by every rebuild: changes to one would not last.
void refuseCopy(const PyComponent& c) {
    if (c.get().isCopy()) {
        const assembly::ComponentPattern* p = c.assembly.assembly().model().pattern(c.get().pattern);
        fail(QStringLiteral("%1 is a copy that %2 makes: change that pattern or the component it copies. A copy alone "
                            "can be hidden, or left out with delete().")
                 .arg(c.get().name, p ? p->name : QStringLiteral("a pattern")));
    }
}

// Parts made in place stay on what they were made on.
void refuseHeld(const PyComponent& c) {
    if (const QString why = assembly::heldInPlace(c.assembly.assembly().model(), c.get()); !why.isEmpty()) {
        fail(why);
    }
}

// Says so when a drag or turn has left a component where it was.
void warnIfHeld(const PyComponent& c, const assembly::Placement& before, const assembly::Placement& now, bool turning,
                const QString& inner = {}) {
    const bool turned = std::abs(now.rotation.Dot(before.rotation)) < 1.0 - 1e-9; // about 0.01 degrees
    if (turned || (!turning && !now.position.IsEqual(before.position, 1e-4))) {
        return;
    }
    const QLatin1String what(turning ? "turn" : "move");
    QString why;
    for (const assembly::Mate& m : c.assembly.assembly().model().mates) {
        if ((m.refs[0].component == c.id || m.refs[1].component == c.id) && m.warning && why.isEmpty()) {
            why = QLatin1Char(' ') + m.message; // gears that lock each other
        }
    }
    if (!inner.isEmpty()) {
        warn(QStringLiteral("%1/%2 did not %3: the mates in %1 and those of this assembly hold it there.%4").arg(c.get().name, inner, what, why));
        return;
    }
    warn(c.get().fixed ? QStringLiteral("%1 did not %2: it is fixed.").arg(c.get().name, what)
                       : QStringLiteral("%1 did not %2: its mates hold it there.%3").arg(c.get().name, what, why));
}

// Pulls the point `grab` of a component, or of the part `inner` in a flexible sub-assembly, towards `to`.
void pull(const PyComponent& c, const QUuid& inner, const gp_Pnt& from, const gp_Pnt& target) {
    refuseCopy(c);
    refuseHeld(c);
    assembly::AssemblyDocument& d = c.assembly.assembly();
    const gp_Pnt local = from.Transformed(c.get().placement.trsf().Inverted());
    assembly::Drag grip = inner.isNull() ? assembly::gripOn(d.model(), c.id, local) : assembly::gripInside(d.model(), c.id, inner, local);
    const int steps = std::max(1, static_cast<int>(std::ceil(from.Distance(target) / 5.0)));
    const auto where = [&c, &grip] { // of the part it holds
        const auto inside = c.get().inside.find(grip.inside);
        return inside == c.get().inside.end() ? c.get().placement
                                              : assembly::Placement::of(c.get().placement.trsf() * inside->second.trsf());
    };
    const assembly::Placement before = where();
    for (int i = 1; i <= steps; ++i) {
        grip.world = gp_Pnt(from.XYZ() + (target.XYZ() - from.XYZ()) * (static_cast<double>(i) / steps));
        d.drag(grip);
    }
    d.endDrag(QStringLiteral("Move Component"));
    if (from.Distance(target) > 1e-6) {
        const assembly::Component* held = inner.isNull() || !c.get().assembly ? nullptr : c.get().assembly->component(inner);
        warnIfHeld(c, before, where(), false, held ? held->name : QString());
    }
}

void dragComponent(const PyComponent& c, const py::object& grab, const py::object& to) {
    pull(c, {}, pointOf(grab), pointOf(to));
}

void changeComponent(const PyComponent& c, const QString& what, const std::function<void(assembly::Component&)>& edit) {
    refuseCopy(c);
    change(c.assembly, what, [&](assembly::AssemblyModel& m) { edit(*m.component(c.id)); });
}

void changePattern(const PyPattern& p, const QString& what, const std::function<void(assembly::ComponentPattern&)>& edit) {
    p.get();
    change(p.assembly, what, [&](assembly::AssemblyModel& m) { edit(*m.pattern(p.id)); });
}

PySide datumSide(const PyComponent& component, const std::string& name, const std::string& element,
                 const doc::PartModel& part, const std::vector<doc::ExternalReference::Step>& inside = {}) {
    for (const auto& f : part.features) {
        if (part.featureName(f) == q(name)) {
            PySide side{component.assembly, {}};
            side.ref.kind = assembly::MateRef::Kind::Datum;
            side.ref.component = component.id;
            side.ref.datum = {f.id, q(element).toLower().toStdString()};
            side.ref.inside = inside;
            if (assembly::datumAxes(part, side.ref.datum)) {
                return side;
            }
        }
    }
    throw Error("Choose an existing point, coordinate system or connection point and a valid element.");
}

PySide planeSide(const PyAssembly& a, const QUuid& component, const std::string& name) {
    PySide side{a, {}};
    side.ref.kind = assembly::MateRef::Kind::Plane;
    side.ref.component = component;
    const QString wanted = q(name).trimmed().toLower();
    const std::array<const char*, 3> names{"front", "top", "right"};
    for (size_t i = 0; i < names.size(); ++i) {
        if (wanted == QLatin1String(names[i]) || wanted == QLatin1String(names[i]) + QLatin1String(" plane")) {
            side.ref.plane = static_cast<int>(i);
            return side;
        }
    }
    throw Error("A plane is \"Front\", \"Top\" or \"Right\", not '" + name + "'.");
}

PySide originSide(const PyAssembly& a, const QUuid& component) {
    PySide side{a, {}};
    side.ref.kind = assembly::MateRef::Kind::Origin;
    side.ref.component = component;
    return side;
}

// A side on a flexible sub-assembly is told by where its file has the face or edge, wherever it is now.
void flexibleRef(const PyAssembly& a, assembly::MateRef& ref, const TopoDS_Shape& own) {
    const assembly::Component* c = a.assembly().model().component(ref.component);
    if (c && c->flexible) {
        ref = assembly::referenceTo(*c, own).value_or(ref);
    }
}

assembly::MateRef mateRef(const PyAssembly& a, const py::handle& value) {
    const auto own = [&a](const PyDocument& d) {
        if (d.base != a.base) {
            throw Error("That belongs to another document: take the faces from the assembly's components.");
        }
    };
    assembly::MateRef ref;
    if (py::isinstance<PyFace>(value)) {
        const auto f = value.cast<PyFace>();
        own(f.document);
        ref.kind = assembly::MateRef::Kind::Face;
        ref.component = f.owner;
        ref.face = f.ref;
        flexibleRef(a, ref, f.own);
    } else if (py::isinstance<PyEdge>(value)) {
        const auto e = value.cast<PyEdge>();
        own(e.document);
        ref.kind = assembly::MateRef::Kind::Edge;
        ref.component = e.owner;
        ref.edge = e.ref();
        flexibleRef(a, ref, e.own);
    } else if (py::isinstance<PySide>(value)) {
        const auto s = value.cast<PySide>();
        own(s.assembly);
        ref = s.ref;
    } else if (py::isinstance<PyComponent>(value)) {
        const auto c = value.cast<PyComponent>();
        own(c.assembly);
        ref.kind = assembly::MateRef::Kind::Component;
        ref.component = c.id;
    } else if (py::isinstance<py::str>(value)) {
        ref = planeSide(a, QUuid(), value.cast<std::string>()).ref;
    } else {
        throw py::type_error("a mate joins faces and edges of components, their plane() or origin, or planes of the assembly");
    }
    return ref;
}

// The direction of a step or a pattern: what a mate can join, or "X", "Y", "Z" of the assembly, "-X" for the other way.
assembly::MateRef directionRef(const PyAssembly& a, const py::handle& value, bool& reverse) {
    if (py::isinstance<py::str>(value)) {
        QString text = q(value.cast<std::string>()).trimmed().toUpper();
        const bool back = text.startsWith(QLatin1Char('-'));
        if (back || text.startsWith(QLatin1Char('+'))) {
            text.remove(0, 1);
        }
        for (const auto& [axis, plane] : {std::pair("X", "Right"), std::pair("Y", "Top"), std::pair("Z", "Front")}) {
            if (text == QLatin1String(axis)) {
                reverse = reverse != back;
                return planeSide(a, QUuid(), plane).ref;
            }
        }
        if (text != QLatin1String("FRONT") && text != QLatin1String("TOP") && text != QLatin1String("RIGHT")) {
            throw Error("A direction is \"X\", \"Y\" or \"Z\" (\"-X\": the other way), \"Front\", \"Top\" or \"Right\" for the normal "
                        "of that plane, or a face or edge of a component, not '" + value.cast<std::string>() + "'.");
        }
    }
    return mateRef(a, value);
}

// Its name in scripts: "rack_pinion" for RackPinion.
std::string scriptTypeName(assembly::MateType type) {
    return type == assembly::MateType::RackPinion ? "rack_pinion" : QString::fromLatin1(assembly::mateTypeName(type)).toLower().toStdString();
}

constexpr assembly::MateType kScriptMates[] = {
    assembly::MateType::Coincident, assembly::MateType::Parallel, assembly::MateType::Perpendicular,
    assembly::MateType::Tangent,    assembly::MateType::Concentric, assembly::MateType::Distance,
    assembly::MateType::Angle,      assembly::MateType::Lock,       assembly::MateType::Gear,
    assembly::MateType::RackPinion, assembly::MateType::Screw,      assembly::MateType::Hinge,
    assembly::MateType::Slot,       assembly::MateType::Cam,
};

bool isPair(const py::object& v) { return py::isinstance<py::sequence>(v) && !py::isinstance<py::str>(v) && py::len(v) == 2; }

// A mate's value from a script: mm or degrees by type; a gear's is the two pitch diameters.
void setMateValue(assembly::Mate& mate, const py::object& value, const Units& units) {
    using assembly::MateType;
    switch (mate.type) {
    case MateType::Distance:
    case MateType::RackPinion:
    case MateType::Screw: mate.value = lengthOf(value, units); break;
    case MateType::Angle:
        mate.value = degreesOf(value);
        if (mate.value > 180.0) {
            throw Error("Two directions are 0 to 180 degrees apart. Use flip=True for the supplementary angle, or a hinge.");
        }
        break;
    case MateType::Gear: {
        if (!isPair(value)) {
            throw Error("A gear mate's value is the two gears' pitch diameters, (first, second).");
        }
        const auto pair = value.cast<py::sequence>();
        mate.value = lengthOf(pair[0], units);
        mate.value2 = lengthOf(pair[1], units);
        if (mate.value2 <= 0.0) {
            throw Error("A gear's pitch diameter is more than 0.");
        }
        break;
    }
    default: throw Error("Only distance, angle, gear, rack_pinion and screw mates have a value.");
    }
    if (mate.value < 0.0) {
        throw Error("The value of a mate cannot be negative: use flip=True for the other side.");
    }
    if ((mate.type == MateType::Gear || mate.type == MateType::RackPinion || mate.type == MateType::Screw) && mate.value <= 0.0) {
        throw Error(mate.type == MateType::Screw ? "A screw's pitch is more than 0." : "A pitch diameter is more than 0.");
    }
}

// Limits from a script: None, or (smallest, largest) in mm or degrees.
void setMateLimits(assembly::Mate& mate, const py::object& limits, const Units& units) {
    if (limits.is_none()) {
        mate.limited = false;
        return;
    }
    if (!assembly::hasLimits(mate.type)) {
        throw Error("Only distance, angle and hinge mates have limits.");
    }
    if (!isPair(limits)) {
        throw Error("Limits are (smallest, largest).");
    }
    const auto pair = limits.cast<py::sequence>();
    const bool angle = mate.type != assembly::MateType::Distance;
    const auto one = [&](const py::handle& v) { return angle ? degreesOf(py::reinterpret_borrow<py::object>(v)) : lengthOf(py::reinterpret_borrow<py::object>(v), units); };
    mate.minimum = one(pair[0]);
    mate.maximum = one(pair[1]);
    if (mate.minimum > mate.maximum) {
        throw Error("The smallest limit is more than the largest.");
    }
    if (mate.type != assembly::MateType::Hinge && mate.minimum < 0.0) {
        throw Error("A distance or angle cannot be less than 0: use flip=True for the other side.");
    }
    if (mate.type == assembly::MateType::Angle && mate.maximum > 180.0) {
        throw Error("The limits of an angle mate are from 0 to 180 degrees: two directions are never further apart. "
                    "Use a hinge for a wider range.");
    }
    if (mate.type == assembly::MateType::Hinge && mate.maximum - mate.minimum >= 360.0) {
        throw Error("A hinge's limits are less than a whole turn apart. Without limits it turns freely.");
    }
    mate.limited = true;
}

// An error where a side given for the mate would do nothing.
void checkSides(const assembly::AssemblyModel& m, const assembly::Mate& mate, bool flip, bool aligned) {
    if (!flip && !aligned) {
        return;
    }
    const assembly::solver::Matters matters = assembly::whatMatters(m, mate);
    if (flip && !matters.flip) {
        throw Error("flip does nothing to a " + scriptTypeName(mate.type) + " mate of these two." +
                    (matters.alignment ? " Use aligned=True or False to have them look the same way or at each other." : ""));
    }
    if (aligned && !matters.alignment) {
        throw Error("aligned does nothing to a " + scriptTypeName(mate.type) + " mate of these two." +
                    (matters.flip ? " Use flip=True for the other side." : ""));
    }
}

PyMate addMate(const PyAssembly& a, const std::string& type, const py::object& first, const py::object& second,
               const py::object& value, const py::object& flip, const py::object& aligned, const std::string& name,
               const py::object& limits) {
    assembly::Mate mate;
    bool known = false;
    QString wanted = q(type).toLower();
    wanted.remove(QLatin1Char(' ')).remove(QLatin1Char('_')).remove(QLatin1Char('-'));
    if (wanted == QLatin1String("rackandpinion")) {
        wanted = QStringLiteral("rackpinion");
    }
    for (const assembly::MateType t : kScriptMates) {
        if (wanted.compare(QLatin1String(assembly::mateTypeName(t)), Qt::CaseInsensitive) == 0) {
            mate.type = t;
            known = true;
        }
    }
    if (!known) {
        throw Error("There is no mate '" + type + "': \"coincident\", \"parallel\", \"perpendicular\", \"tangent\", "
                    "\"concentric\", \"distance\", \"angle\", \"lock\", \"gear\", \"rack_pinion\", \"screw\", \"hinge\", "
                    "\"slot\" or \"cam\".");
    }
    assembly::AssemblyDocument& d = a.assembly();
    mate.refs = {mateRef(a, first), mateRef(a, second)};
    if (mate.type == assembly::MateType::Lock ? mate.refs[0].component == mate.refs[1].component
                                              : assembly::onOnePart(d.model(), mate.refs[0], mate.refs[1])) {
        throw Error("A mate joins two different components.");
    }
    if (mate.type == assembly::MateType::Lock) {
        for (assembly::MateRef& ref : mate.refs) {
            const QUuid component = ref.component;
            ref = {};
            ref.kind = assembly::MateRef::Kind::Component;
            ref.component = component;
        }
    }
    if (mate.type == assembly::MateType::Lock || mate.type == assembly::MateType::Hinge) {
        assembly::lockWhereTheyAre(d.model(), mate);
    }
    if (mate.type == assembly::MateType::Distance || mate.type == assembly::MateType::Angle) {
        mate.value = 0.0; // a script says where they go; they are not measured
    } else {
        assembly::startValues(d.model(), mate);
    }
    if (!value.is_none() && !limits.is_none()) {
        throw Error("Give a value or limits, not both: with limits the mate goes anywhere between them.");
    }
    if (value.is_none() && limits.is_none() && (mate.type == assembly::MateType::Distance || mate.type == assembly::MateType::Angle)) {
        throw Error(mate.type == assembly::MateType::Distance ? "Give the distance in mm (0 to touch), or limits=(smallest, largest)."
                                                              : "Give the angle in degrees, or limits=(smallest, largest).");
    }
    if (!value.is_none()) {
        setMateValue(mate, value, d.units());
    }
    setMateLimits(mate, limits, d.units());
    // What the caller leaves open goes the nearest way; an angle is the one asked for, not its supplement.
    const std::optional<bool> side = !flip.is_none() ? std::optional(flip.cast<bool>())
                                     : mate.type == assembly::MateType::Angle ? std::optional(false)
                                                                               : std::nullopt;
    if (mate.type != assembly::MateType::Lock) {
        assembly::orient(d.model(), mate, side);
    }
    if (!aligned.is_none()) {
        mate.alignment = aligned.cast<bool>() ? assembly::Alignment::Aligned : assembly::Alignment::AntiAligned;
        checkSides(d.model(), mate, false, true);
    }
    checkSides(d.model(), mate, !flip.is_none() && flip.cast<bool>(), false);
    QString warning;
    change(
        a, QStringLiteral("New Mate"),
        [&](assembly::AssemblyModel& m) {
            mate.name = name.empty() ? assembly::mateName(m, mate.type) : q(name);
            m.mates.push_back(mate);
        },
        [&](const assembly::AssemblyModel& m) {
            const assembly::Mate& made = *m.mate(mate.id);
            if (made.state != assembly::MateState::Ok && made.state != assembly::MateState::Redundant) {
                fail(QStringLiteral("%1 (%2): %3").arg(made.name, QLatin1String(assembly::mateStateName(made.state)).toString().toLower(),
                                                       made.message));
            }
            warning = made.warning ? made.message : QString();
        });
    if (!warning.isEmpty()) {
        warn(warning);
    }
    return {a, mate.id};
}

struct PyExplodedView {
    PyAssembly assembly;
    QUuid id;

    const assembly::ExplodedView& get() const {
        const assembly::ExplodedView* v = assembly.assembly().model().explodedView(id);
        if (!v) {
            throw Error("The exploded view has been deleted.");
        }
        return *v;
    }
};

// The components a step or pattern takes: one component or a list of them, of this assembly.
std::vector<QUuid> componentIds(const PyAssembly& a, const py::object& components, const char* what) {
    std::vector<QUuid> ids;
    const auto take = [&](const py::handle& h) {
        if (!py::isinstance<PyComponent>(h)) {
            throw py::type_error(what);
        }
        const auto c = h.cast<PyComponent>();
        if (c.assembly.base != a.base) {
            throw Error("That component belongs to another assembly.");
        }
        c.get();
        if (std::ranges::find(ids, c.id) == ids.end()) {
            ids.push_back(c.id);
        }
    };
    if (py::isinstance<PyComponent>(components)) {
        take(components);
    } else {
        for (const py::handle h : components) {
            take(h);
        }
    }
    return ids;
}

// A component inside a sub-assembly.
struct PyInner {
    PyComponent owner;
    QUuid id;

    std::vector<doc::ExternalReference::Step> parents;

    const assembly::Component& get(gp_Trsf* placement = nullptr, bool shown = false) const {
        const auto* c = &owner.get();
        if (placement) *placement = shown ? c->shown() : c->placement.trsf();
        const auto descend = [&](QUuid child) {
            const auto& children = shown && c->apart ? c->apart->assembly : c->assembly;
            c = children ? children->component(child) : nullptr;
            if (placement && c) *placement = *placement * (shown ? c->shown() : c->placement.trsf());
        };
        for (auto step : parents) {
            descend(step.component);
            if (!c || c->fileId != step.file) throw Error("The sub-assembly has been replaced.");
        }
        descend(id);
        if (!c) {
            throw Error("That component is not in the sub-assembly any more.");
        }
        return *c;
    }

    auto path() const {
        auto result = parents;
        result.push_back({id, get().fileId});
        return result;
    }

    PySide datum(const std::string& name, const std::string& element) const {
        const auto& c = get();
        if (!c.part || c.suppressed) throw Error("Choose a loaded part.");
        return datumSide(owner, name, element, *c.part, path());
    }
};

assembly::ExplodeStep explodeStep(const PyAssembly& a, const py::object& components, const py::object& along,
                                  const py::object& distance, bool reverse) {
    assembly::ExplodeStep s;
    py::list whole;
    const auto take = [&](const py::handle& h) {
        if (!py::isinstance<PyInner>(h)) {
            whole.append(h);
            return;
        }
        const auto inner = h.cast<PyInner>();
        if (!inner.parents.empty()) throw Error("Choose a direct child of the sub-assembly to move.");
        if (inner.owner.assembly.base != a.base) {
            throw Error("That belongs to another document: a step moves components of the assembly.");
        }
        inner.get();
        s.inside.emplace_back(inner.owner.id, inner.id);
    };
    if (py::isinstance<py::list>(components) || py::isinstance<py::tuple>(components)) {
        for (const py::handle h : components) {
            take(h);
        }
    } else {
        take(components);
    }
    if (!whole.empty() || s.inside.empty()) {
        s.components = componentIds(a, whole, "a step moves components of the assembly");
    }
    if (s.empty()) {
        throw Error("A step moves at least one component.");
    }
    s.direction = directionRef(a, along, reverse);
    s.distance = lengthOf(distance, a.assembly().units());
    s.reverse = reverse;
    return s;
}

// An error when a step of the exploded view `id` goes nowhere.
std::function<void(const assembly::AssemblyModel&)> stepsWork(const QUuid& id) {
    return [id](const assembly::AssemblyModel& m) {
        // The new step alone: one from before may have lost its direction since.
        const assembly::ExplodedView* now = m.explodedView(id);
        if (!now || now->message.isEmpty() || now->steps.empty()) {
            return;
        }
        assembly::AssemblyModel alone = m;
        alone.explodedView(id)->steps = {now->steps.back()};
        assembly::explode(alone);
        if (const QString why = alone.explodedView(id)->message; !why.isEmpty()) {
            fail(QStringLiteral("%1: %2").arg(now->name, QString(why).replace(QStringLiteral("Step 1:"), QStringLiteral("Step %1:").arg(now->steps.size()))));
        }
    };
}

// Changes an exploded view and shows it; an error (and no change) when a step it adds goes nowhere.
void changeExploded(const PyExplodedView& v, const QString& what, const std::function<void(assembly::ExplodedView&)>& edit,
                    bool checkSteps = false) {
    v.get();
    change(
        v.assembly, what,
        [&](assembly::AssemblyModel& m) {
            edit(*m.explodedView(v.id));
            m.exploded = v.id;
        },
        checkSteps ? stepsWork(v.id) : nullptr);
}

// The name for a new or renamed exploded view: one of its own, as drawings find it by that.
QString explodedName(const assembly::AssemblyModel& m, const std::string& name, const QUuid& own) {
    const QString wanted = q(name).trimmed();
    if (wanted.isEmpty()) {
        throw Error("Give the exploded view a name.");
    }
    for (const assembly::ExplodedView& v : m.explodedViews) {
        if (v.id != own && v.name.compare(wanted, Qt::CaseInsensitive) == 0) {
            fail(QStringLiteral("There is an exploded view called %1 already.").arg(v.name));
        }
    }
    return wanted;
}

// Copies to leave out, from a script: numbers, or (component, number) for one of several.
std::vector<assembly::ComponentPattern::Skip> skipFrom(const assembly::ComponentPattern& p, const py::object& skip) {
    assembly::ComponentPattern out;
    out.seeds = p.seeds;
    for (const py::handle h : skip) {
        QUuid of;
        py::object number = py::reinterpret_borrow<py::object>(h);
        if (isPair(number)) {
            const auto pair = number.cast<py::sequence>();
            if (!py::isinstance<PyComponent>(pair[0])) {
                throw py::type_error("skip lists copy numbers, or (component, number)");
            }
            of = pair[0].cast<PyComponent>().id;
            if (std::ranges::find(p.seeds, of) == p.seeds.end()) {
                throw Error("skip names a component that the pattern does not copy.");
            }
            number = pair[1];
        }
        const int copy = number.cast<int>();
        if (copy < 1 || copy >= p.count) {
            throw Error("skip lists copy numbers, from 1 (the original is 0) to " + std::to_string(std::max(p.count - 1, 1)) + ".");
        }
        if (of.isNull()) {
            for (const QUuid& s : p.seeds) {
                out.leaveOut(s, copy);
            }
        } else {
            out.leaveOut(of, copy);
        }
    }
    return out.skip;
}

PyPattern addPattern(const PyAssembly& a, assembly::ComponentPattern::Kind kind, const py::object& components,
                     const py::object& direction, int count, double spacing, bool reverse, const std::string& name,
                     const py::object& skip = py::tuple()) {
    assembly::ComponentPattern p;
    p.kind = kind;
    const auto seed = [&](const py::handle& h) {
        if (!py::isinstance<PyComponent>(h)) {
            throw py::type_error("a pattern copies components of the assembly");
        }
        const auto c = h.cast<PyComponent>();
        if (c.assembly.base != a.base) {
            throw Error("That component belongs to another assembly.");
        }
        if (c.get().isCopy()) {
            throw Error(u8(c.get().name) + " is itself a copy: pattern the component it copies.");
        }
        p.seeds.push_back(c.id);
    };
    if (py::isinstance<PyComponent>(components)) {
        seed(components);
    } else {
        for (const py::handle h : components) {
            seed(h);
        }
    }
    if (p.seeds.empty()) {
        throw Error("A pattern needs a component to copy.");
    }
    p.direction = kind == assembly::ComponentPattern::Kind::Mirror ? mateRef(a, direction) : directionRef(a, direction, reverse);
    p.count = count;
    p.spacing = finite(spacing, "The spacing");
    p.reverse = reverse;
    if (count < 2) {
        throw Error("A pattern has at least 2 of each component: the one there is and a copy.");
    }
    if (count > assembly::kMaxPatternCount) {
        throw Error("A pattern has up to " + std::to_string(assembly::kMaxPatternCount) + " of each component.");
    }
    p.skip = skipFrom(p, skip);
    QString why;
    change(
        a, QStringLiteral("Component Pattern"),
        [&](assembly::AssemblyModel& m) {
            p.name = name.empty() ? assembly::patternName(m) : q(name);
            m.patterns.push_back(p);
        },
        [&](const assembly::AssemblyModel& m) {
            const assembly::ComponentPattern* made = m.pattern(p.id);
            if (made && !made->message.isEmpty()) {
                why = QStringLiteral("%1: %2").arg(made->name, made->message);
                if (std::ranges::none_of(m.components, [&p](const assembly::Component& c) { return c.pattern == p.id; })) {
                    fail(why); // it makes nothing
                }
            }
        });
    if (!why.isEmpty()) {
        warn(why);
    }
    return {a, p.id};
}

PyComponent insertStandard(const PyAssembly& a, const std::string& standard, const py::object& size, const py::object& length,
                           const py::object& hole, const py::object& near, const py::object& at, const py::object& fixed,
                           bool thread, const std::string& ifChanged) {
    if (ifChanged != "use" && ifChanged != "new" && ifChanged != "replace") {
        throw Error("if_changed is \"use\", \"new\" or \"replace\", not '" + ifChanged + "'.");
    }
    assembly::AssemblyDocument& d = a.assembly();
    if (hole.is_none() && !near.is_none()) {
        throw Error("near says which end of a hole: give the hole too.");
    }
    if (!hole.is_none() && !at.is_none()) {
        throw Error("Give a hole or a place (at), not both: a hole says where it goes.");
    }
    const assembly::StandardFamily* family = assembly::standardFamily(q(standard));
    if (!family) {
        QStringList known;
        for (const assembly::StandardFamily& f : assembly::standardFamilies()) {
            known << f.id;
        }
        fail(QStringLiteral("There is no standard part '%1': %2.").arg(q(standard), known.join(QStringLiteral(", "))));
    }
    std::optional<assembly::HoleFit> fit;
    if (!hole.is_none()) {
        if (!py::isinstance<PyFace>(hole)) {
            throw py::type_error("hole is the round face of a hole in a component");
        }
        QString why;
        fit = assembly::holeAt(d.model(), mateRef(a, hole), near.is_none() ? std::nullopt : std::optional(pointOf(near)), &why,
                               family->kind);
        if (!fit) {
            fail(why);
        }
    }
    assembly::StandardPart part{family->id};
    part.modelledThread = thread;
    if (!size.is_none()) {
        part.size = q(size.cast<std::string>()).trimmed();
        for (const QString& known : family->sizes) {
            if (known.compare(part.size, Qt::CaseInsensitive) == 0) {
                part.size = known; // as the table writes it: it goes into the file's name
            }
        }
    }
    if (fit) {
        if (const std::optional<assembly::StandardPart> sized = assembly::partForHole(*family, *fit, part.size)) {
            part.size = sized->size;
            part.length = sized->length;
            const double through = fit->thread > 0.0 ? fit->threadAt : fit->stack;
            const bool screw = family->hasLength() && family->kind != assembly::StandardKind::DowelPin;
            if (screw && length.is_none() && fit->tapped == 0.0 && part.length < through - 1e-6) {
                warn(QStringLiteral("%1 %2 comes up to %3 mm long: it does not reach through the %4 mm it goes into.")
                         .arg(family->id, part.size)
                         .arg(part.length)
                         .arg(std::round(through * 100.0) / 100.0));
            }
        }
    }
    if (!length.is_none()) {
        if (py::isinstance<py::str>(length)) {
            // "3/4" for an inch part
            const QString text = q(length.cast<std::string>()).simplified();
            // "2-1/4" and "2 1/4" are two and a quarter inches, not a subtraction; "3/4" is a fraction.
            static const QRegularExpression inches(QStringLiteral("^(?:(\\d+)[- ])?(\\d+)/(\\d+)\\s*(?:in|\")?$"));
            const QRegularExpressionMatch m = inches.match(text);
            part.length = 0.0;
            for (const double mm : family->lengths(part.size)) {
                if (family->lengthName(mm) == text) {
                    part.length = mm;
                }
            }
            if (part.length == 0.0 && family->inch && m.hasMatch() && m.captured(3).toInt() > 0) {
                part.length = 25.4 * (m.captured(1).toInt() + m.captured(2).toDouble() / m.captured(3).toInt());
            }
            if (part.length == 0.0) { // without a unit it is in that of the part, whatever the assembly's is
                Units units = d.units();
                units.system = family->inch ? UnitSystem::Inch : UnitSystem::Millimetre;
                part.length = lengthOf(length, units);
            }
        } else {
            part.length = lengthOf(length, d.units());
        }
        if (family->hasLength() && !(part.length > 0.0)) {
            throw Error("The length has to be more than 0.");
        }
    }
    if (part.size.isEmpty()) {
        fail(fit ? QStringLiteral("No %1 fits a hole of %2 mm.").arg(family->id).arg(fit->diameter)
                 : QStringLiteral("Give the size of %1: %2.").arg(family->id, family->sizes.join(QStringLiteral(", "))));
    }
    if (family->hasLength() && part.length <= 0.0 && !family->lengths(part.size).empty()) {
        part.length = family->lengths(part.size).front();
    }
    assembly::Placement placement;
    if (!at.is_none()) {
        placement.position = pointOf(at).XYZ();
    }
    QString error;
    const QUuid id = assembly::insertStandardPart(d, part, fit, placement,
                                                  fixed.is_none() ? std::nullopt : std::optional(fixed.cast<bool>()), &error,
                                                  ifChanged == "new"       ? assembly::IfChanged::New
                                                  : ifChanged == "replace" ? assembly::IfChanged::Replace
                                                                           : assembly::IfChanged::Use);
    if (id.isNull()) {
        fail(error);
    }
    if (const assembly::Component* c = d.model().component(id); c && !c->instead.isEmpty()) {
        warn(c->name + QStringLiteral(": ") + c->instead);
    }
    return {a, id};
}

// A component of the part or assembly `source`, a document or a file name; not in the assembly yet.
assembly::Component componentOf(const PyAssembly& a, const py::handle& source) {
    assembly::AssemblyDocument& d = a.assembly();
    QString path;
    if (py::isinstance<PyDocument>(source)) {
        const doc::DocumentBase& other = source.cast<PyDocument&>().get();
        path = other.filePath();
        if (path.isEmpty() || other.isModified()) {
            fail(QStringLiteral("Save %1 first: an assembly uses files.").arg(other.title()));
        }
        path = QFileInfo(path).absoluteFilePath();
    } else {
        path = pathOf(source);
    }
    const assembly::PartCache::Opening own(d.cache(), d.filePath());
    const assembly::PartCache::Entry& entry = d.cache().get(path);
    if (!entry.part) {
        fail(entry.error);
    }
    if (entry.assembly && assembly::usesFile(*entry.assembly, d.filePath())) {
        d.cache().forget(path); // read while this one was closed to it
        fail(QStringLiteral("%1 uses this assembly: it cannot go into it.").arg(QFileInfo(path).fileName()));
    }
    assembly::Component c;
    c.file = path;
    c.fileId = entry.part->fileId;
    return c;
}

PyComponent insert(const PyAssembly& a, const py::object& source, const py::object& at, const py::object& fixed) {
    assembly::Component c = componentOf(a, source);
    c.fixed = fixed.is_none() ? a.assembly().model().components.empty() : fixed.cast<bool>();
    if (!at.is_none()) {
        c.placement.position = pointOf(at).XYZ();
    }
    change(a, QStringLiteral("Insert Component"), [&](assembly::AssemblyModel& m) {
        c.name = assembly::componentName(m, c.file);
        m.components.push_back(c);
    });
    return {a, c.id};
}

// A place from a script: a point, or three rows of four numbers as Component.matrix gives.
assembly::Placement placementOf(const py::handle& value) {
    assembly::Placement p;
    const auto rows = py::isinstance<py::sequence>(value) ? py::reinterpret_borrow<py::sequence>(value) : py::sequence();
    if (rows.size() < 3 || !py::isinstance<py::sequence>(rows[0])) {
        p.position = pointOf(value).XYZ();
        return p;
    }
    constexpr const char* kForm = " A place is a point (x, y, z) or a matrix: three rows of four numbers, each row's last one how far it "
                                  "moves, like ((1, 0, 0, 50), (0, 1, 0, 20), (0, 0, 1, 0)). A fourth row can only be (0, 0, 0, 1).";
    double m[4][4]{};
    if (rows.size() > 4) {
        throw Error("This matrix has " + std::to_string(rows.size()) + " rows." + kForm);
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto row = rows[i].cast<std::vector<double>>();
        if (row.size() != 4) {
            throw Error("A row of this matrix has " + std::to_string(row.size()) + " numbers." + kForm);
        }
        for (size_t k = 0; k < 4; ++k) {
            m[i][k] = finite(row[k], "A place");
        }
    }
    if (rows.size() == 4 && !(std::abs(m[3][0]) + std::abs(m[3][1]) + std::abs(m[3][2]) < 1e-9 && std::abs(m[3][3] - 1.0) < 1e-9)) {
        const bool other = std::abs(m[0][3]) + std::abs(m[1][3]) + std::abs(m[2][3]) < 1e-9 && std::abs(m[3][3] - 1.0) < 1e-9;
        throw Error(std::string(other ? "This matrix is the other way round, with the move in its last row: swap its rows and columns."
                                      : "The fourth row of this matrix is not (0, 0, 0, 1).") + kForm);
    }
    const gp_XYZ x(m[0][0], m[1][0], m[2][0]), y(m[0][1], m[1][1], m[2][1]), z(m[0][2], m[1][2], m[2][2]);
    if (std::abs(x.Modulus() - 1.0) > 1e-6 || std::abs(y.Modulus() - 1.0) > 1e-6 || std::abs(x.Dot(y)) > 1e-6 || !x.Crossed(y).IsEqual(z, 1e-6)) {
        throw Error("The rows of a place turn and move a component: they cannot stretch or mirror it.");
    }
    gp_Trsf t;
    t.SetValues(m[0][0], m[0][1], m[0][2], m[0][3], m[1][0], m[1][1], m[1][2], m[1][3], m[2][0], m[2][1], m[2][2], m[2][3]);
    return assembly::Placement::of(t);
}

std::vector<PyComponent> insertMany(const PyAssembly& a, const py::object& source, const py::object& places, const py::object& fixed) {
    std::vector<assembly::Component> made;
    for (const py::handle h : places) {
        made.emplace_back().placement = placementOf(h);
    }
    const bool one = py::isinstance<PyDocument>(source) || py::isinstance<py::str>(source) || py::hasattr(source, "__fspath__");
    const auto fill = [&](assembly::Component& c, const assembly::Component& from) {
        c.file = from.file;
        c.fileId = from.fileId;
        c.fixed = !fixed.is_none() && fixed.cast<bool>();
    };
    if (one) {
        const assembly::Component from = componentOf(a, source);
        for (assembly::Component& c : made) {
            fill(c, from);
        }
    } else {
        size_t n = 0;
        for (const py::handle h : source) {
            if (n < made.size()) {
                fill(made[n], componentOf(a, h));
            }
            ++n;
        }
        if (n != made.size()) {
            throw Error("Give one source, or one for each place: " + std::to_string(n) + " sources, " + std::to_string(made.size()) + " places.");
        }
    }
    if (made.empty()) {
        return {};
    }
    if (fixed.is_none() && a.assembly().model().components.empty()) {
        made.front().fixed = true;
    }
    change(a, QStringLiteral("Insert Components"), [&](assembly::AssemblyModel& m) {
        std::set<QString> used;
        for (const assembly::Component& c : m.components) {
            used.insert(c.name);
        }
        std::map<QString, int> next; // the number to try, by file name
        for (assembly::Component& c : made) {
            const QString base = QFileInfo(c.file).completeBaseName();
            int& n = next.try_emplace(base, 1).first->second;
            do {
                c.name = QStringLiteral("%1<%2>").arg(base).arg(n++);
            } while (!used.insert(c.name).second);
            m.components.push_back(c);
        }
    });
    std::vector<PyComponent> out;
    for (const assembly::Component& c : made) {
        out.push_back({a, c.id});
    }
    return out;
}

template <class T, class Get>
std::vector<T> ofBodies(const PyComponent& c, Get&& get) {
    std::vector<T> all;
    const TopLoc_Location placed(c.get().placement.trsf());
    for (const doc::Body& b : c.part().bodies) {
        std::vector<T> some = get(b.named, placed);
        all.insert(all.end(), std::make_move_iterator(some.begin()), std::make_move_iterator(some.end()));
    }
    return all;
}

std::vector<PyFace> componentFaces(const PyComponent& c, const ShapeFilter& filter) {
    return ofBodies<PyFace>(c, [&](const kernel::NamedShape& body, const TopLoc_Location& placed) {
        return facesOf(c.assembly, c.id, body, placed, filter);
    });
}
std::vector<PyEdge> componentEdges(const PyComponent& c, const ShapeFilter& filter) {
    return ofBodies<PyEdge>(c, [&](const kernel::NamedShape& body, const TopLoc_Location& placed) {
        return edgesOf(c.assembly, c.id, body, placed, filter);
    });
}

// With how many parts, those in sub-assemblies one by one, are in a file and how many were left out.
py::dict withCounts(py::dict out, const assembly::AssemblyModel& model) {
    const assembly::PartCount n = assembly::countParts(model);
    out["components"] = n.shown;
    out["hidden"] = n.hidden;
    out["suppressed"] = n.suppressed;
    return out;
}

py::dict exportTo(const PyAssembly& a, const py::object& path, const std::string& quality, const py::object& tolerance, bool exploded,
                  bool atOrigin, bool boardParts, bool copper, bool plated, double minHeight) {
    const QString file = outputPath(path);
    if (exploded && a.assembly().model().exploded.isNull()) {
        throw Error("No exploded view is shown: show one first (assembly.exploded_views[0].explode()).");
    }
    if (QFileInfo(file).suffix().compare(QLatin1String("urdf"), Qt::CaseInsensitive) == 0) {
        if (exploded || atOrigin) {
            throw Error("A robot description has the assembly as its mates put it: leave exploded and at_origin out.");
        }
        const assembly::AssemblyDocument& d = a.assembly();
        const assembly::UrdfResult r = assembly::exportUrdf(d.model(), d.title(), file, exportOptions(quality, tolerance, true));
        if (!r.ok) {
            fail(r.error);
        }
        for (const QString& note : r.notes) {
            py::module_::import("warnings").attr("warn")(u8(note), py::arg("stacklevel") = 2);
        }
        return py::dict("path"_a = u8(QDir::toNativeSeparators(file)), "links"_a = r.links, "joints"_a = r.joints, "moving"_a = r.moving);
    }
    const std::optional<kernel::ExportFormat> format = kernel::exportFormatFor(file.toStdWString());
    if (!format) {
        throw Error("The file name has to end in .step, .iges, .brep, .stl, .obj, .glb, .3mf or .urdf.");
    }
    kernel::ExportOptions options = exportOptions(quality, tolerance, kernel::isMeshFormat(*format));
    options.atOrigin = atOrigin;
    const assembly::AssemblyDocument& d = a.assembly();
    assembly::AssemblyExport whole;
    try {
        whole = board::finishedAssembly(d.model(), kernel::isMeshFormat(*format), exploded,
                                        {boardParts, copper, plated, minHeight});
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
    if (whole.instances.empty()) {
        throw Error("The assembly has no visible components to export.");
    }
    const kernel::ExportResult r =
        kernel::exportAssembly(u8(d.title()), whole.parts, whole.instances, file.toStdWString(), *format, options, whole.groups);
    if (!r.ok) {
        throw Error(r.error);
    }
    if (!r.warning.empty()) {
        warn(QString::fromStdString(r.warning));
    }
    py::dict out = exported(file, r, atOrigin);
    out["positions"] = exploded ? "exploded" : "assembled";
    return withCounts(std::move(out), d.model());
}

struct PyStudy {
    PyAssembly owner;
    QUuid id;

    const assembly::MotionStudy& get() const {
        if (const auto* s = assembly::studyOf(owner.assembly().model(), id)) {
            return *s;
        }
        throw Error("This study has been deleted.");
    }

    const assembly::Recording& result() const {
        if (!get().result) {
            throw Error("Run this study first.");
        }
        return *get().result;
    }

    void save(assembly::MotionStudy study, bool recorded = false) const {
        if (!recorded) {
            study.result.reset();
        }
        change(owner, QStringLiteral("Motion Study"), [&](assembly::AssemblyModel& m) {
            for (auto& s : m.studies) {
                if (s.id == id) {
                    s = std::move(study);
                    return;
                }
            }
            m.studies.push_back(std::move(study));
        });
    }

    void check(const PyComponent& c) const {
        if (owner.base != c.assembly.base) {
            throw Error("Choose a component of this assembly.");
        }
        c.get();
    }
};

// A study's motor, as it is now.
struct PyMotor {
    PyStudy study;
    QUuid mate;

    const assembly::Motor& get() const {
        for (const assembly::Motor& m : study.get().motors) {
            if (m.mate == mate) {
                return m;
            }
        }
        throw Error("This motor has been removed.");
    }
};

void nameIsFree(const PyAssembly& a, const QUuid& id, const std::string& name) {
    if (assembly::studyNameTaken(a.assembly().model(), id, q(name))) {
        throw Error("There is a motion study called '" + name + "' already.");
    }
}

void settings(assembly::MotionStudy& study, const std::string& name, double seconds, int fps) {
    if (q(name).trimmed().isEmpty() || !(seconds > 0) || fps < 1 || fps > 1000 || seconds * fps > 100000) {
        throw Error("Give the study a name, positive duration and 1–1000 fps, up to 100000 intervals.");
    }
    study.name = q(name);
    study.seconds = seconds;
    study.fps = fps;
}

void bindMotion(py::module_& m) {
    using namespace assembly;
    py::class_<PyMotor>(m, "Motor", "What drives a mate in a motion study. MotionStudy.motor() with the same mate changes it.")
        .def_property_readonly("mate", [](const PyMotor& m) { return PyMate{m.study.owner, m.get().mate}; })
        .def_property_readonly("speed", [](const PyMotor& m) { return m.get().speed; }, "mm or degrees a second.")
        .def_property_readonly("start", [](const PyMotor& m) { return m.get().start; }, "mm or degrees at time zero.")
        .def_property_readonly("keys", [](const PyMotor& m) { return m.get().keys; }, "[(second, value), ...], empty without a table.")
        .def_property_readonly("smooth", [](const PyMotor& m) { return m.get().smooth; })
        .def_property_readonly("expression", [](const PyMotor& m) { return u8(m.get().expression); }, "Its formula in t, or \"\".")
        .def("remove", [](const PyMotor& m) {
            m.get();
            auto copy = m.study.get();
            std::erase_if(copy.motors, [&](const Motor& x) { return x.mate == m.mate; });
            m.study.save(copy);
        }, "Remove it from the study.")
        .def("__repr__", [](const PyMotor& m) {
            return reprOf("Motor", [&] { return "<Motor on " + u8(PyMate{m.study.owner, m.get().mate}.get().name) + ">"; });
        });

    py::class_<PyStudy>(m, "MotionStudy", "A saved motor programme and its recorded assembly placements.")
        .def_property("name", [](const PyStudy& s) { return u8(s.get().name); },
                      [](const PyStudy& s, const std::string& name) {
                          auto copy = s.get();
                          nameIsFree(s.owner, s.id, name);
                          settings(copy, name, copy.seconds, copy.fps);
                          s.save(copy, true);
                      })
        .def_property("seconds", [](const PyStudy& s) { return s.get().seconds; },
                      [](const PyStudy& s, double seconds) {
                          auto copy = s.get();
                          settings(copy, u8(copy.name), seconds, copy.fps);
                          s.save(copy);
                      })
        .def_property("fps", [](const PyStudy& s) { return s.get().fps; },
                      [](const PyStudy& s, int fps) {
                          auto copy = s.get();
                          settings(copy, u8(copy.name), copy.seconds, fps);
                          s.save(copy);
                      })
        .def("motor", [](const PyStudy& s, const PyMate& mate, double speed, double start,
                          const std::vector<std::pair<double, double>>& keys, bool smooth,
                          const std::string& expression) {
            if (mate.assembly.base != s.owner.base) {
                throw Error("Choose a mate of this assembly.");
            }
            if ((speed != 0. || start != 0.) && (!keys.empty() || !expression.empty())) {
                throw Error("speed and start do nothing beside keys or an expression: give one of the three.");
            }
            if (smooth && keys.empty()) {
                throw Error("smooth is for keys: give keys=[(second, value), ...].");
            }
            Motor motor{mate.id, speed, start, keys, smooth, q(expression)};
            if (auto error = motorError(s.owner.assembly().model(), motor); !error.isEmpty()) {
                fail(error);
            }
            auto copy = s.get();
            std::erase_if(copy.motors, [&](const auto& existing) { return existing.mate == mate.id; });
            copy.motors.push_back(motor);
            s.save(copy);
        }, "mate"_a, py::kw_only(), "speed"_a = 0., "start"_a = 0., "keys"_a = py::tuple(),
           "smooth"_a = false, "expression"_a = "",
           "Add or replace a motor. Use start + speed*t, keys=[(second, value), ...] with optional smooth "
           "interpolation, or an expression in t (seconds). Values are mm or degrees. Concentric turns "
           "are relative to the initial position, hinge turns to the hinge zero.")
        .def("remove_motor", [](const PyStudy& s, const PyMate& mate) {
            auto copy = s.get();
            if (mate.assembly.base != s.owner.base ||
                !std::erase_if(copy.motors, [&](const auto& motor) { return motor.mate == mate.id; })) {
                throw Error("This mate has no motor in the study.");
            }
            s.save(copy);
        }, "mate"_a, "Remove the motor on this mate.")
        .def_property_readonly("motors", [](const PyStudy& s) {
            std::vector<PyMotor> all;
            for (const auto& motor : s.get().motors) {
                all.push_back({s, motor.mate});
            }
            return all;
        }, "Its motors.")
        .def("delete", [](const PyStudy& s) {
            s.get();
            change(s.owner, QStringLiteral("Delete Study"), [&](AssemblyModel& m) {
                std::erase_if(m.studies, [&](const MotionStudy& study) { return study.id == s.id; });
            });
        }, "Delete the study and its recording.")
        .def("contact", [](const PyStudy& s, const std::vector<PyComponent>& parts) {
            auto copy = s.get();
            copy.solids.clear();
            for (const auto& c : parts) {
                s.check(c);
                if (std::ranges::find(copy.solids, c.id) != copy.solids.end()) {
                    fail(QStringLiteral("%1 is given twice.").arg(c.get().name));
                }
                copy.solids.push_back(c.id);
            }
            if (copy.solids.size() == 1) {
                throw Error("Contact is between two components or more.");
            }
            s.save(copy);
        }, "components"_a, "Check for contact between these solid components, two or more. Pass [] to disable.")
        .def_property_readonly("contact_components", [](const PyStudy& s) {
            std::vector<PyComponent> all;
            for (const QUuid& id : s.get().solids) {
                if (s.owner.assembly().model().component(id)) {
                    all.push_back({s.owner, id});
                }
            }
            return all;
        }, "The components it checks for contact.")
        .def("run", [](const PyStudy& s) {
            auto copy = s.get();
            copy.result = recordMotion(s.owner.assembly().model(), copy);
            if (copy.result->frames.empty()) {
                fail(copy.result->stopped);
            }
            s.save(copy, true);
            return copy.result->frames.size();
        }, "Record placements and return the frame count, including time zero. Check stopped for an early stop.")
        .def_property_readonly("stopped", [](const PyStudy& s) { return u8(s.result().stopped); },
                               "First unreachable frame and reason, or an empty string.")
        .def_property_readonly("notes", [](const PyStudy& s) { return u8(s.result().notes); },
                               "Motors that asked for more than their mates' limits allow, and from when, or an empty string.")
        .def_property_readonly("recorded", [](const PyStudy& s) { return s.get().result != nullptr; },
                               "Whether there is a recording. Changing the study throws it away.")
        .def_property_readonly("out_of_date", [](const PyStudy& s) {
            return outOfDate(s.owner.assembly().committed(), s.result());
        }, "Whether the assembly has changed since the recording: a part or mate changed, or a component moved. The recording "
           "still gives the old motion then; run the study again.")
        .def("check_cables", [](const PyStudy& s, bool clashes) {
            py::list cables;
            try {
                for (const auto& cable : checkCables(s.owner.assembly().committed(), s.result(), clashes)) {
                    py::list samples;
                    for (const auto& f : cable.samples) {
                        py::list hits;
                        for (const auto& name : f.clashes) hits.append(u8(name));
                        samples.append(py::dict("time"_a=f.time, "slack"_a=f.slack, "at"_a=tupleOf(f.at.XYZ()),
                            "radius"_a=std::isfinite(f.radius) ? py::cast(f.radius) : py::none(),
                            "bend_at"_a=tupleOf(f.bend.XYZ()), "short"_a=cable.isShort(f),
                            "tight"_a=cable.isTight(f), "clashes"_a=hits));
                    }
                    cables.append(py::dict("name"_a=u8(cable.name), "wire"_a=u8(cable.wire.toString(QUuid::WithoutBraces)),
                        "available"_a=cable.available, "flexes"_a=cable.flexes, "limit"_a=cable.limit, "samples"_a=samples,
                        "least_slack"_a=cable.shortest, "tightest"_a=cable.tightest));
                }
            } catch (const std::exception& e) {
                throw Error(e.what());
            }
            return cables;
        }, "clashes"_a=false, "Whether the cables of this assembly (not those inside a sub-assembly) are long enough and bent wide "
           "enough at every recorded moment: an estimate, in which what a cable does not need hangs between its guides. A list of "
           "dicts: name, wire, available (its cut length less what the ends take), flexes (False: its guides carry it along as it "
           "is), limit (its smallest bend radius, 0 when its data has none), samples, and least_slack and tightest, the numbers of "
           "two samples. Each sample has time, slack (negative: too short), at (the guide that has moved farthest), radius (None: "
           "straight), bend_at, short, tight, and clashes, the names of the parts it touches when `clashes` asks for them (slower).")
        .def("assembly_at", [](const PyStudy& s, int frame) {
            AssemblyModel posed = s.owner.assembly().committed();
            const auto& r = s.result();
            const int count = int(r.frames.size());
            if (frame < -count || frame >= count) {
                throw py::index_error("there is no such frame");
            }
            if (!restoreFrame(posed, r, frame < 0 ? frame + count : frame)) {
                throw Error("Components were added or deleted since the recording: run the study again.");
            }
            QString error;
            auto* made = qobject_cast<AssemblyDocument*>(host().create(doc::DocumentType::Assembly, s.owner.assembly().units(), &error));
            if (!made) {
                fail(error);
            }
            PyAssembly out;
            out.base = made;
            change(out, QStringLiteral("Motion Frame"), [&](AssemblyModel& m) {
                m.components = posed.components;
                m.patterns = posed.patterns;
                m.scene = posed.scene;
                for (Component& c : m.components) {
                    c.fixed = true;
                }
            });
            return out;
        }, "frame"_a, "A new assembly document with everything where it was at a zero-based frame (-1: the last), fixed and without "
           "mates: for a picture, an export or an interference check of that moment.")
        .def_property_readonly("times", [](const PyStudy& s) {
            std::vector<double> times;
            for (const auto& f : s.result().frames) {
                times.push_back(f.time);
            }
            return times;
        }, "Times of the recorded frames in seconds.")
        .def_property_readonly("contacts", [](const PyStudy& s) {
            py::list frames;
            int i = 0;
            for (const auto& f : s.result().frames) {
                if (f.contact) {
                    frames.append(i);
                }
                ++i;
            }
            return frames;
        }, "Zero-based indices of frames stopped by contact.")
        .def("placement", [](const PyStudy& s, int frame, const PyComponent& c) {
            s.check(c);
            const auto& r = s.result();
            const auto it = std::find(r.components.begin(), r.components.end(), c.id);
            if (it == r.components.end() || frame < 0 || frame >= int(r.frames.size())) {
                throw Error("Choose a recorded frame and component.");
            }
            const auto& p = r.frames[frame].poses[it - r.components.begin()];
            const auto& q = p.rotation;
            return py::make_tuple(tupleOf(p.position), py::make_tuple(q.X(), q.Y(), q.Z(), q.W()));
        }, "frame"_a, "component"_a, "Recorded (position, quaternion xyzw) at a zero-based frame.")
        .def("values", [](const PyStudy& s, const PyComponent& c, const std::string& quantity,
                           const py::object& point, const py::object& other, const py::object& to, int axis) {
            s.check(c);
            const QStringList names{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z"),
                                    QStringLiteral("angle"), QStringLiteral("speed"), QStringLiteral("distance")};
            const int index = int(names.indexOf(q(quantity).toLower()));
            if (index < 0 || axis < 0 || axis > 2) {
                throw Error("Choose x, y, z, angle, speed or distance and axis 0, 1 or 2.");
            }
            MotionPlot plot;
            plot.quantity = MotionQuantity(index);
            plot.component = c.id;
            plot.axis = axis;
            if (!point.is_none()) {
                plot.point = pointOf(point);
            }
            if (!other.is_none()) {
                const auto component = other.cast<PyComponent>();
                s.check(component);
                plot.other = component.id;
            }
            if (!to.is_none()) {
                plot.otherPoint = pointOf(to);
            }
            auto values = motionValues(s.result(), plot);
            if (values.empty()) {
                throw Error("Choose a recorded component.");
            }
            return values;
        }, "component"_a, "quantity"_a, py::kw_only(), "point"_a = py::none(), "other"_a = py::none(),
           "to"_a = py::none(), "axis"_a = 2,
           "Plot x, y, z, speed (mm/s), angle (degrees about world axis 0, 1 or 2) or distance (mm). "
           "Points are local to their component. Without other, to is a world point.")
        .def("export_csv", [](const PyStudy& s, const py::object& path) {
            QString error;
            if (!exportMotionCsv(s.owner.assembly().committed(), s.result(), outputPath(path), &error)) {
                fail(error);
            }
        }, "path"_a, "Write time, contact and all recorded placements as CSV. The columns are named after the components: \"arm<1>.x_mm\".");
}

} // namespace

std::optional<std::pair<PyAssembly, QUuid>> routeComponent(
    const py::handle& value, std::vector<doc::ExternalReference::Step>& inside) {
    if (py::isinstance<PyInner>(value)) {
        auto c = value.cast<PyInner>();
        inside = c.path();
        return std::pair{c.owner.assembly, c.owner.id};
    }
    if (!py::isinstance<PyComponent>(value)) return {};
    auto c = value.cast<PyComponent>();
    c.get();
    return std::pair{c.assembly, c.id};
}

void defineAssembly(py::module_& m) {
    m.def("electrical_parts", [] {
        using namespace py::literals;
        py::list result;
        for (const auto& family : doc::fittingFamilies()) {
            py::list choices;
            for (const auto& p : family.choices) {
                py::dict values;
                for (auto it = p.sizes.begin(); it != p.sizes.end(); ++it) values[py::str(u8(it.key()))] = it.value();
                choices.append(py::dict("name"_a = u8(doc::fittingDescription(p)), "sizes"_a = values,
                                        "rows"_a = p.rows, "count"_a = p.count, "source"_a = u8(p.source)));
            }
            result.append(py::dict("kind"_a = u8(family.kind), "name"_a = u8(family.name), "choices"_a = choices));
        }
        return result;
    }, "Electrical standard parts and their presets in order. Sizes are in mm and wire areas in mm². "
       "The source names the catalogue dimensions. Other values are estimates for layout.");
    m.def(
        "import_assembly",
        [](const py::object& path, const py::object& folder) {
            const QString file = pathOf(path);
            if (!QFileInfo::exists(file)) {
                PyErr_SetString(PyExc_FileNotFoundError, u8(file).c_str());
                throw py::error_already_set();
            }
            if (kernel::importFormatFor(file.toStdWString()) != kernel::ImportFormat::Step) {
                throw Error("Only a STEP file holds an assembly: open this one as a part.");
            }
            const kernel::ImportResult read = kernel::importFile(file.toStdWString());
            if (!read.ok) {
                throw Error(read.error);
            }
            const QString to = folder.is_none() ? assembly::importFolderFor(file) : pathOf(folder);
            const QString target = QDir(to).filePath(QFileInfo(file).completeBaseName() + QStringLiteral(".blasm"));
            if (QFileInfo::exists(target)) {
                fail(QStringLiteral("There is already %1.").arg(QDir::toNativeSeparators(target)));
            }
            const assembly::ImportedAssembly made = assembly::importStepAssembly(kernel::assemblyOf(read), file, to, {});
            QString error = made.error;
            if (!made.ok || !assembly::saveAssembly(made.model, target, &error)) {
                fail(error);
            }
            doc::DocumentBase* d = host().open(target, &error);
            if (!d) {
                fail(error);
            }
            return wrap(d);
        },
        "path"_a, "folder"_a = py::none(),
        "Opens a STEP file as an assembly: a part file for each part it has, in `folder` (a new one beside it if left out), an "
        "assembly file for each sub-assembly, and one that puts them all where the STEP file does. Components keep the names they "
        "have there. bl.open() makes one part of it, with a body for each.");
    m.def(
        "standard_parts",
        [] {
            py::list all;
            for (const assembly::StandardFamily& f : assembly::standardFamilies()) {
                py::dict family;
                family["standard"] = u8(f.id);
                family["name"] = u8(f.name);
                py::list sizes;
                for (const QString& s : f.sizes) {
                    sizes.append(u8(s));
                }
                family["sizes"] = sizes;
                family["has_length"] = f.hasLength();
                all.append(family);
            }
            return all;
        },
        "The standard parts Assembly.insert_standard() makes: a list of {\"standard\", \"name\", \"sizes\", "
        "\"has_length\"}.");

    py::class_<PySide>(m, "Reference", "A component or assembly reference for mates and linked sketches.");

    py::class_<PyComponent>(m, "Component", "A part or sub-assembly in an assembly.")
        .def("replace_connector", [](const PyComponent& c, const py::object& source) {
            const auto part = componentOf(c.assembly, source);
            QStringList matches;
            auto why = assembly::replaceConnector(c.assembly.assembly(), c.id, part.file, matches);
            if (!why.isEmpty()) fail(why);
            std::vector<std::string> result;
            for (const auto& line : matches) result.push_back(u8(line));
            return result;
        }, "part"_a, "Swap this connector for a saved part. Return the matches and missing pins by route. "
           "Pins match by number first, then by unique name. Undo restores the old connector.")
        .def_property_readonly("board_parts", [](const PyComponent& c) {
            return c.get().part ? boardParts(c.part()) : py::list();
        }, "Board placements, including pin numbers and nets.")
        .def("board_faces", [](const PyComponent& c, const std::string& name, const py::kwargs& kwargs) {
            return boardFaces(c.assembly, c.id, c.part(), c.get().placement.trsf(), name, filterOf(kwargs, c.assembly.get().units()));
        }, "name"_a, kBoardFacesHelp)
        .def_property_readonly("board_part", [](const PyComponent& c) {
            return boardDocument(c.assembly, c.id);
        }, "Open the linked board part to undo, redo or save its edits.")
        .def("changes", [](const PyComponent& c) { return boardChanges(c.part(), {}); },
             "List board changes and affected references without applying them.")
        .def("reload", [](const PyComponent& c) {
            return boardChanges(c.part(), {}, [&]() -> doc::Document& {
                return boardDocument(c.assembly, c.id).part();
            });
        }, "Reload the linked board. Undo or save on board_part. Returns the list of changes.")
        .def_property(
            "configuration", [](const PyComponent& c) { return u8(c.get().configuration); },
            [](const PyComponent& c, const std::string& name) {
                const auto& item = c.get();
                const auto& entry = c.assembly.assembly().cache().get(item.file, q(name));
                if (!entry.part) {
                    fail(entry.error);
                }
                changeComponent(c, QStringLiteral("Configuration"), [&](assembly::Component& x) {
                    x.configuration = q(name);
                });
            },
            "Part configuration name. An empty string follows the part's active configuration.")
        .def_property_readonly(
            "shown_configuration",
            [](const PyComponent& c) {
                const auto& item = c.get();
                return u8(item.part && !item.assembly ? item.part->activeConfiguration : QString());
            },
            "The configuration it has: the one set here, or the active one of its file. Empty for a sub-assembly.")
        .def_property_readonly(
            "overrides",
            [](const PyComponent& c) {
                py::dict cells;
                const auto& item = c.get();
                if (const auto* row = item.part && !item.assembly ? doc::configuration(*item.part, item.part->activeConfiguration) : nullptr) {
                    for (auto it = row->cells.begin(); it != row->cells.end(); ++it) {
                        cells[py::str(u8(it.key()))] = u8(it.value());
                    }
                }
                return cells;
            },
            "What that configuration sets otherwise than the part: {\"Height\": \"25.4\", \"material\": \"Brass\"}.")
        .def_property_readonly(
            "material",
            [](const PyComponent& c) {
                const auto& item = c.get();
                return u8(item.part && !item.assembly ? item.part->material.name : QString());
            },
            "The material of its part as it is here, with its configuration; empty if it has none, and for a sub-assembly.")
        .def_property_readonly(
            "mass",
            [](const PyComponent& c) -> py::object {
                const assembly::MassSummary m = assembly::massOf(c.get());
                return m.weighed() ? py::object(py::float_(m.mass)) : py::object(py::none());
            },
            "Of it, or of all in a sub-assembly, in g; None if a part has no material.")
        .def_property(
            "name", [](const PyComponent& c) { return u8(c.get().name); },
            [](const PyComponent& c, const std::string& name) {
                const QString wanted = q(name).trimmed();
                if (wanted.isEmpty()) {
                    throw Error("Give the component a name.");
                }
                if (assembly::nameTaken(c.assembly.assembly().model(), wanted, c.get().id)) {
                    fail(QStringLiteral("There is another component called %1.").arg(wanted));
                }
                changeComponent(c, QStringLiteral("Rename"), [&](assembly::Component& x) { x.name = wanted; });
            })
        .def_property_readonly("path", [](const PyComponent& c) { return u8(QDir::toNativeSeparators(c.get().file)); })
        .def_property(
            "position", [](const PyComponent& c) { return tupleOf(c.get().placement.position); },
            [](const PyComponent& c, const py::object& at) {
                const gp_XYZ to = pointOf(at).XYZ();
                refuseHeld(c);
                changeComponent(c, QStringLiteral("Move Component"), [&](assembly::Component& x) { x.placement.position = to; });
            },
            "Where its part's origin is. Mates put a floating component back where it fits, as near as they allow.")
        .def(
            "rotate",
            [](const PyComponent& c, const py::object& axis, const py::object& angle, const py::object& about) {
                const gp_Ax1 line(about.is_none() ? gp_Pnt(c.get().placement.position) : pointOf(about), directionOf(axis));
                const double radians = degreesOf(angle) * std::numbers::pi / 180.0;
                refuseCopy(c);
                refuseHeld(c);
                if (c.get().fixed || !assembly::isMated(c.assembly.assembly().model(), c.id)) {
                    gp_Trsf turn;
                    turn.SetRotation(line, radians);
                    changeComponent(c, QStringLiteral("Rotate Component"), [&](assembly::Component& x) {
                        x.placement = assembly::Placement::of(turn * x.placement.trsf());
                    });
                    return;
                }
                // Mated: turned as a mouse would, a few degrees at a time, with what the mates join to it.
                assembly::AssemblyDocument& d = c.assembly.assembly();
                const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(radians) / (std::numbers::pi / 12.0))));
                gp_Trsf turn;
                turn.SetRotation(line, radians / steps);
                const assembly::Placement before = c.get().placement;
                for (int i = 0; i < steps; ++i) {
                    d.turn(c.id, turn);
                }
                d.endDrag(QStringLiteral("Rotate Component"));
                if (radians != 0.0) {
                    warnIfHeld(c, before, c.get().placement, true);
                }
            },
            "axis"_a, "angle"_a, "about"_a = py::none(),
            "Turns it about a direction through its origin (or the point `about`). A mated component turns as far as its "
            "mates let it, and what they join to it (gears, a screw) turns with it.")
        .def("drag", &dragComponent, "grab"_a, "to"_a,
             "Pulls its point `grab` towards `to`, as a mouse would: it goes as near as its mates let it, and what they join "
             "to it moves with it. In a flexible sub-assembly that moves the part with that point, as InnerComponent.drag().")
        .def_property_readonly(
            "matrix",
            [](const PyComponent& c) {
                const gp_Trsf t = c.get().placement.trsf();
                py::list rows;
                for (int i = 1; i <= 3; ++i) {
                    rows.append(py::make_tuple(t.Value(i, 1), t.Value(i, 2), t.Value(i, 3), t.Value(i, 4)));
                }
                return py::tuple(rows);
            },
            "Where it sits: three rows of four numbers.")
        .def_property(
            "fixed", [](const PyComponent& c) { return c.get().fixed; },
            [](const PyComponent& c, bool on) {
                changeComponent(c, on ? QStringLiteral("Fix") : QStringLiteral("Float"), [on](assembly::Component& x) { x.fixed = on; });
            })
        .def_property(
            "hidden", [](const PyComponent& c) { return c.get().hidden; },
            [](const PyComponent& c, bool on) {
                c.get();
                change(c.assembly, on ? QStringLiteral("Hide") : QStringLiteral("Show"),
                       [&](assembly::AssemblyModel& m) { assembly::setHidden(m, {{c.id, on}}); });
            },
            "Whether it is not shown. A copy of a pattern can be hidden alone; hiding what it copies hides the copies too.")
        .def_property(
            "suppressed", [](const PyComponent& c) { return c.get().suppressed; },
            [](const PyComponent& c, bool on) {
                changeComponent(c, on ? QStringLiteral("Suppress") : QStringLiteral("Unsuppress"),
                                [on](assembly::Component& x) { x.suppressed = on; });
            })
        .def_property(
            "flexible", [](const PyComponent& c) { return c.get().flexible; },
            [](const PyComponent& c, bool on) {
                if (on && !c.get().assembly) {
                    throw Error("Only a sub-assembly can be flexible.");
                }
                changeComponent(c, on ? QStringLiteral("Make Flexible") : QStringLiteral("Make Rigid"),
                                [on](assembly::Component& x) { x.flexible = on; });
            },
            "Of a sub-assembly: its own mates let its parts move here too, for a mechanism inside it. Otherwise it is one "
            "solid lump, as its own file has it. A sub-assembly inside a flexible one moves as one.")
        .def_property_readonly(
            "components",
            [](const PyComponent& c) {
                std::vector<PyInner> all;
                if (const auto& own = c.get().assembly) {
                    for (const assembly::Component& i : own->components) {
                        all.push_back({c, i.id});
                    }
                }
                return all;
            },
            "Of a sub-assembly: the components in it, for exploded views and to see where a flexible one has them.")
        .def_property_readonly("freedom", [](const PyComponent& c) { return c.get().freedom; },
                               "How many ways it can still move: 0 is fully placed, 6 is free.")
        .def_property_readonly("message", [](const PyComponent& c) { return u8(c.get().message); },
                               "What is wrong, if something is: its file is gone, or a feature or an equation in it fails.")
        .def("plane", [](const PyComponent& c, const std::string& name) { return planeSide(c.assembly, c.get().id, name); }, "name"_a,
             "Its \"Front\", \"Top\" or \"Right\" plane, to mate.")
        .def_property_readonly("origin", [](const PyComponent& c) { return originSide(c.assembly, c.get().id); })
        .def("coordinate_system", [](const PyComponent& c, const std::string& name, const std::string& element) {
            if (q(element).toLower() == QLatin1String("point")) {
                throw Error("Use reference_point for a point feature.");
            }
            return datumSide(c, name, element, c.part());
        }, "name"_a, "element"_a = "frame",
        "A coordinate system by feature name. Mate whole frames with coincident, or choose origin, x, y, z, xy, "
        "yz or zx. A linked sketch uses the selected axis as its normal.")
        .def("reference_point", [](const PyComponent& c, const std::string& name) {
            return datumSide(c, name, "point", c.part());
        }, "name"_a, "A reference point by feature name for a mate or the origin of a linked sketch.")
        .def(
            "to_part",
            [](const PyComponent& c, const py::object& point, bool direction) {
                const gp_Trsf back = c.get().placement.trsf().Inverted();
                return tupleOf(direction ? gp_Vec(directionOf(point)).Transformed(back).XYZ() : pointOf(point).Transformed(back).XYZ());
            },
            "point"_a, py::kw_only(), "direction"_a = false,
            "A point of the assembly in its part's own coordinates, for face_at() and filters; direction=True for a direction.")
        .def(
            "to_assembly",
            [](const PyComponent& c, const py::object& point, bool direction) {
                const gp_Trsf at = c.get().placement.trsf();
                return tupleOf(direction ? gp_Vec(directionOf(point)).Transformed(at).XYZ() : pointOf(point).Transformed(at).XYZ());
            },
            "point"_a, py::kw_only(), "direction"_a = false,
            "A point of its part in the assembly's coordinates, where the component is now; direction=True for a direction.")
        .def(
            "faces",
            [](const PyComponent& c, const py::kwargs& kwargs) {
                return componentFaces(c, filterOf(kwargs, c.assembly.get().units()));
            },
            "Its faces. Filters as for Part.faces(), in the part's own directions; the center, normal and axis of the faces it "
            "gives are the assembly's, where the component is now.")
        .def(
            "edges",
            [](const PyComponent& c, const py::kwargs& kwargs) {
                return componentEdges(c, filterOf(kwargs, c.assembly.get().units()));
            },
            "Its edges. Filters as for Part.edges(), in the part's own directions; their start, middle and end are the "
            "assembly's, where the component is now.")
        .def("face_at", [](const PyComponent& c, const py::object& at) { return nearest(componentFaces(c, {}), pointOf(at)); },
             "point"_a, "The face nearest to a point in the part's own coordinates; to_part() gives those of a point of the assembly.")
        .def("edge_at", [](const PyComponent& c, const py::object& at) { return nearest(componentEdges(c, {}), pointOf(at)); },
             "point"_a, "The edge nearest to a point in the part's own coordinates; to_part() gives those of a point of the assembly.")
        .def_property_readonly(
            "pattern",
            [](const PyComponent& c) {
                return c.get().isCopy() ? py::cast(PyPattern{c.assembly, c.get().pattern}) : py::object(py::none());
            },
            "The pattern that makes it, or None for a component of its own.")
        .def_property_readonly(
            "exploded", [](const PyComponent& c) { return tupleOf(c.get().exploded.XYZ()); },
            "How far the exploded view shown moves it from its position; (0, 0, 0) when it does not.")
        .def(
            "delete",
            [](const PyComponent& c) {
                c.get();
                change(c.assembly, QStringLiteral("Delete"), [&](assembly::AssemblyModel& m) { assembly::deleteComponents(m, {c.id}); });
            },
            "Deletes it with its mates and the copies patterns make of it. A copy is left out of its pattern "
            "(ComponentPattern.skip brings it back).")
        .def("__eq__", [](const PyComponent& a, const PyComponent& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyComponent& c) { return qHash(c.id); })
        .def("__repr__", [](const PyComponent& c) {
            return reprOf("Component", [&] { return "<Component " + u8(c.get().name) + ">"; });
        });

    py::class_<PyMate>(m, "Mate")
        .def_property_readonly("contacts", [](const PyMate& m) {
            std::vector<std::pair<std::string, std::string>> pairs;
            const auto& mate = m.get();
            if (mate.state == assembly::MateState::Ok || mate.state == assembly::MateState::Redundant)
                for (const auto& [socket, plug] : mate.contacts) pairs.emplace_back(u8(plug), u8(socket));
            return pairs;
        }, "Touching (plug pin, socket pin) numbers, empty when the mate does not hold.")
        .def_property_readonly("name", [](const PyMate& m) { return u8(m.get().name); })
        .def_property_readonly("type", [](const PyMate& m) { return scriptTypeName(m.get().type); })
        .def_property_readonly("state", [](const PyMate& m) { return u8(QString::fromLatin1(assembly::mateStateName(m.get().state)).toLower()); })
        .def_property_readonly("message", [](const PyMate& m) { return u8(m.get().message); })
        .def_property(
            "value",
            [](const PyMate& m) {
                const assembly::Mate& x = m.get();
                return x.type == assembly::MateType::Gear ? py::object(py::make_tuple(x.value, x.value2)) : py::object(py::float_(x.value));
            },
            [](const PyMate& m, const py::object& value) {
                assembly::Mate changed = m.get();
                if (changed.limited) {
                    fail(QStringLiteral("%1 goes anywhere between its limits: change those, or set limits = None first.").arg(changed.name));
                }
                setMateValue(changed, value, m.assembly.get().units());
                change(m.assembly, QStringLiteral("Edit Mate"), [&](assembly::AssemblyModel& model) { *model.mate(m.id) = changed; });
            },
            "mm of a distance mate, degrees of an angle mate; the pitch diameters of a gear mate, (first, second), and of a "
            "rack_pinion's pinion; a screw's pitch, mm a turn.")
        .def_property(
            "limits",
            [](const PyMate& m) {
                const assembly::Mate& x = m.get();
                return x.limited ? py::object(py::make_tuple(x.minimum, x.maximum)) : py::object(py::none());
            },
            [](const PyMate& m, const py::object& limits) {
                assembly::Mate changed = m.get();
                setMateLimits(changed, limits, m.assembly.get().units());
                if (changed.limited && !m.get().limited && changed.type == assembly::MateType::Hinge) {
                    assembly::lockWhereTheyAre(m.assembly.assembly().model(), changed); // its angle counts from here
                }
                change(m.assembly, QStringLiteral("Edit Mate"), [&](assembly::AssemblyModel& model) { *model.mate(m.id) = changed; });
            },
            "Distance, angle and hinge mates: None, or (smallest, largest) it keeps within, mm or degrees (a hinge's from "
            "where it was made, or its limits set).")
        .def_property(
            "flip", [](const PyMate& m) { return m.get().flip; },
            [](const PyMate& m, bool on) {
                checkSides(m.assembly.assembly().model(), m.get(), on, false);
                change(m.assembly, QStringLiteral("Edit Mate"), [&](assembly::AssemblyModel& model) { model.mate(m.id)->flip = on; });
            },
            "Whether it is on the other side: of a distance or tangent mate, the angle's supplement, gears that turn the same "
            "way, a left-handed screw.")
        .def_property(
            "aligned", [](const PyMate& m) { return m.get().alignment == assembly::Alignment::Aligned; },
            [](const PyMate& m, bool on) {
                assembly::Mate changed = m.get();
                changed.alignment = on ? assembly::Alignment::Aligned : assembly::Alignment::AntiAligned;
                checkSides(m.assembly.assembly().model(), changed, false, true);
                change(m.assembly, QStringLiteral("Edit Mate"), [&](assembly::AssemblyModel& model) { *model.mate(m.id) = changed; });
            },
            "Whether its two sides look the same way; False: at each other (or opposite ways).")
        .def_property(
            "suppressed", [](const PyMate& m) { return m.get().suppressed; },
            [](const PyMate& m, bool on) {
                m.get();
                change(m.assembly, on ? QStringLiteral("Suppress") : QStringLiteral("Unsuppress"),
                       [&](assembly::AssemblyModel& model) { model.mate(m.id)->suppressed = on; });
            })
        .def("delete",
             [](const PyMate& m) {
                 m.get();
                 change(m.assembly, QStringLiteral("Delete"), [&](assembly::AssemblyModel& model) {
                     assembly::deleteMates(model, {m.id});
                 });
             })
        .def("__eq__", [](const PyMate& a, const PyMate& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyMate& m) { return qHash(m.id); })
        .def("__repr__", [](const PyMate& m) {
            return reprOf("Mate", [&] { return "<Mate " + u8(m.get().name) + ">"; });
        });

    py::class_<PyPattern>(m, "ComponentPattern", "Copies of components in a row, round an axis or mirrored.")
        .def_property(
            "name", [](const PyPattern& p) { return u8(p.get().name); },
            [](const PyPattern& p, const std::string& name) {
                changePattern(p, QStringLiteral("Rename"), [&](assembly::ComponentPattern& x) { x.name = q(name); });
            })
        .def_property_readonly("kind",
                               [](const PyPattern& p) {
                                   switch (p.get().kind) {
                                   case assembly::ComponentPattern::Kind::Linear: return "linear";
                                   case assembly::ComponentPattern::Kind::Circular: return "circular";
                                   case assembly::ComponentPattern::Kind::Mirror: return "mirror";
                                   }
                                   return "linear";
                               },
                               "\"linear\", \"circular\" or \"mirror\".")
        .def_property(
            "count", [](const PyPattern& p) { return p.get().count; },
            [](const PyPattern& p, int n) {
                if (n < 2) {
                    throw Error("A pattern has at least 2 of each component: the one there is and a copy.");
                }
                changePattern(p, QStringLiteral("Edit Pattern"), [n](assembly::ComponentPattern& x) { x.count = n; });
            },
            "How many of each component, with the one copied.")
        .def_property(
            "spacing", [](const PyPattern& p) { return p.get().spacing; },
            [](const PyPattern& p, const py::object& value) {
                const bool circular = p.get().kind == assembly::ComponentPattern::Kind::Circular;
                const double v = circular ? degreesOf(value) : lengthOf(value, p.assembly.assembly().units());
                changePattern(p, QStringLiteral("Edit Pattern"), [v](assembly::ComponentPattern& x) { x.spacing = v; });
            },
            "mm from one copy to the next in a row; degrees round an axis (0: evenly all the way round).")
        .def_property(
            "reverse", [](const PyPattern& p) { return p.get().reverse; },
            [](const PyPattern& p, bool on) {
                changePattern(p, QStringLiteral("Edit Pattern"), [on](assembly::ComponentPattern& x) { x.reverse = on; });
            })
        .def_property(
            "skip",
            [](const PyPattern& p) {
                py::list all;
                for (const assembly::ComponentPattern::Skip& s : p.get().skip) {
                    if (s.seed.isNull()) {
                        all.append(s.copy);
                    } else {
                        all.append(py::make_tuple(PyComponent{p.assembly, s.seed}, s.copy));
                    }
                }
                return all;
            },
            [](const PyPattern& p, const py::object& skip) {
                const auto wanted = skipFrom(p.get(), skip);
                changePattern(p, QStringLiteral("Edit Pattern"), [&wanted](assembly::ComponentPattern& x) { x.skip = wanted; });
            },
            "Copies left out: numbers (1 is the first after the original), or (component, number) for one of several "
            "components it copies.")
        .def_property(
            "suppressed", [](const PyPattern& p) { return p.get().suppressed; },
            [](const PyPattern& p, bool on) {
                changePattern(p, on ? QStringLiteral("Suppress") : QStringLiteral("Unsuppress"),
                              [on](assembly::ComponentPattern& x) { x.suppressed = on; });
            })
        .def_property_readonly("message", [](const PyPattern& p) { return u8(p.get().message); },
                               "Why it makes no copies, or what is not quite as asked; empty when all is well.")
        .def_property_readonly("seeds",
                               [](const PyPattern& p) {
                                   std::vector<PyComponent> all;
                                   for (const QUuid& id : p.get().seeds) {
                                       all.push_back({p.assembly, id});
                                   }
                                   return all;
                               },
                               "The components it copies.")
        .def_property_readonly("copies",
                               [](const PyPattern& p) {
                                   p.get();
                                   std::vector<PyComponent> all;
                                   for (const assembly::Component& c : p.assembly.assembly().model().components) {
                                       if (c.pattern == p.id) {
                                           all.push_back({p.assembly, c.id});
                                       }
                                   }
                                   return all;
                               },
                               "The components it makes.")
        .def("delete",
             [](const PyPattern& p) {
                 p.get();
                 change(p.assembly, QStringLiteral("Delete"), [&](assembly::AssemblyModel& model) { assembly::deletePattern(model, p.id); });
             },
             "Deletes it, its copies and the mates to them.")
        .def("__eq__", [](const PyPattern& a, const PyPattern& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyPattern& p) { return qHash(p.id); })
        .def("__repr__", [](const PyPattern& p) {
            return reprOf("ComponentPattern", [&] { return "<ComponentPattern " + u8(p.get().name) + ">"; });
        });

    py::class_<PyInner>(m, "InnerComponent", "A component inside a sub-assembly (Component.components).")
        .def_property_readonly("name", [](const PyInner& i) { return u8(i.get().name); })
        .def_property_readonly("components", [](const PyInner& i) {
            std::vector<PyInner> result;
            if (auto children = i.get().assembly)
                for (const auto& child : children->components) result.push_back({i.owner, child.id, i.path()});
            return result;
        }, "Components one level deeper, for mates, sketches and route guides.")
        .def("coordinate_system", &PyInner::datum, "name"_a, "element"_a = "frame",
             "A frame, connection or element on this occurrence, as for Component.coordinate_system.")
        .def("reference_point", [](const PyInner& i, const std::string& name) {
            return i.datum(name, "point");
        }, "name"_a, "A point on this occurrence for a mate or linked sketch.")
        .def_property_readonly(
            "position",
            [](const PyInner& i) {
                gp_Trsf at;
                i.get(&at);
                return tupleOf(at.TranslationPart());
            },
            "Where its part's origin is in this assembly.")
        .def_property_readonly(
            "shown_at",
            [](const PyInner& i) {
                gp_Trsf at;
                i.get(&at, true);
                return tupleOf(at.TranslationPart());
            },
            "The same where it is shown: moved by the exploded view shown.")
        .def(
            "drag",
            [](const PyInner& i, const py::object& to, const py::object& grab) {
                if (!i.parents.empty()) throw Error("Choose a direct child of the flexible sub-assembly.");
                const assembly::Component& c = i.owner.get();
                if (!c.flexible) {
                    throw Error(u8(c.name) + " is rigid: what is in it does not move on its own. Set component.flexible = True first.");
                }
                const gp_Pnt from = grab.is_none() ? gp_Pnt((c.placement.trsf() * i.get().placement.trsf()).TranslationPart()) : pointOf(grab);
                pull(i.owner, i.id, from, pointOf(to));
            },
            "to"_a, "grab"_a = py::none(),
            "Pulls it, in a flexible sub-assembly, towards the point `to`, by its point `grab` or by its origin. It goes as near "
            "as the mates in the sub-assembly and those of this assembly let it; another copy of the sub-assembly stays.")
        .def("__eq__", [](const PyInner& a, const PyInner& b) {
            return a.id == b.id && a.owner.id == b.owner.id && a.parents == b.parents;
        }, py::is_operator())
        .def("__hash__", [](const PyInner& i) { return qHash(i.id) ^ qHash(i.owner.id); })
        .def("__repr__", [](const PyInner& i) {
            return reprOf("InnerComponent", [&] { return "<InnerComponent " + u8(i.owner.get().name + QLatin1Char('/') + i.get().name) + ">"; });
        });

    py::class_<PyExplodedView>(m, "ExplodedView",
                               "Components moved apart step by step to show how they go together. Only where they are shown "
                               "changes: placements and mates stay. One exploded view is shown at a time.")
        .def_property(
            "name", [](const PyExplodedView& v) { return u8(v.get().name); },
            [](const PyExplodedView& v, const std::string& name) {
                v.get();
                change(v.assembly, QStringLiteral("Rename"), [&](assembly::AssemblyModel& m) {
                    m.explodedView(v.id)->name = explodedName(m, name, v.id);
                });
            })
        .def_property(
            "lines", [](const PyExplodedView& v) { return v.get().lines; },
            [](const PyExplodedView& v, bool on) {
                v.get();
                change(v.assembly, QStringLiteral("Explode Lines"), [&](assembly::AssemblyModel& m) { m.explodedView(v.id)->lines = on; });
            },
            "Whether it draws explode lines from where each component was to where it is shown.")
        .def(
            "add_step",
            [](const PyExplodedView& v, const py::object& components, const py::object& along, const py::object& distance,
               bool reverse) {
                const assembly::ExplodeStep s = explodeStep(v.assembly, components, along, distance, reverse);
                changeExploded(v, QStringLiteral("Explode Step"), [&s](assembly::ExplodedView& e) { e.steps.push_back(s); }, true);
            },
            "components"_a, "along"_a, "distance"_a, py::kw_only(), "reverse"_a = false,
            "Moves a component (or a list of them) `distance` along a straight edge, an axis, a flat face's normal or "
            "\"X\", \"Y\", \"Z\" (\"-X\": the other way), after the steps before it, and shows the exploded view. Parts of a sub-assembly move alone too: give some of its "
            "`components`.")
        .def(
            "remove_step",
            [](const PyExplodedView& v, int index) {
                const auto n = static_cast<int>(v.get().steps.size());
                if (index < -n || index >= n) {
                    throw py::index_error("there is no such step");
                }
                const auto i = static_cast<size_t>(index < 0 ? index + n : index);
                changeExploded(v, QStringLiteral("Delete Step"), [i](assembly::ExplodedView& e) { e.steps.erase(e.steps.begin() + static_cast<std::ptrdiff_t>(i)); });
            },
            "index"_a, "Takes a step out.")
        .def_property_readonly(
            "steps",
            [](const PyExplodedView& v) {
                py::list all;
                for (const assembly::ExplodeStep& s : v.get().steps) {
                    py::list moved;
                    for (const QUuid& id : s.components) {
                        if (v.assembly.assembly().model().component(id)) { // not a copy a pattern has no more
                            moved.append(PyComponent{v.assembly, id});
                        }
                    }
                    for (const auto& [id, inner] : s.inside) {
                        if (v.assembly.assembly().model().component(id)) {
                            moved.append(PyInner{{v.assembly, id}, inner});
                        }
                    }
                    all.append(py::make_tuple(moved, s.reverse ? -s.distance : s.distance));
                }
                return all;
            },
            "Its steps in order, as (components, distance); a reversed step's distance is negative.")
        .def("explode", [](const PyExplodedView& v) { changeExploded(v, QStringLiteral("Explode"), [](assembly::ExplodedView&) {}); },
             "Shows it.")
        .def(
            "collapse",
            [](const PyExplodedView& v) {
                if (v.assembly.assembly().model().exploded != v.get().id) {
                    return; // another one is shown, or none
                }
                change(v.assembly, QStringLiteral("Collapse"), [](assembly::AssemblyModel& m) { m.exploded = {}; });
            },
            "Puts everything back where its mates put it.")
        .def_property_readonly("shown", [](const PyExplodedView& v) { return v.assembly.assembly().model().exploded == v.get().id; },
                               "Whether it is the exploded view shown.")
        .def_property_readonly("message", [](const PyExplodedView& v) { return u8(v.get().message); },
                               "Which of its steps move nothing while it is shown, and why; empty when all of them do.")
        .def(
            "delete",
            [](const PyExplodedView& v) {
                v.get();
                change(v.assembly, QStringLiteral("Delete"), [&v](assembly::AssemblyModel& m) {
                    std::erase_if(m.explodedViews, [&v](const assembly::ExplodedView& e) { return e.id == v.id; });
                    if (m.exploded == v.id) {
                        m.exploded = {};
                    }
                });
            },
            "Deletes it, collapsed.")
        .def("__eq__", [](const PyExplodedView& a, const PyExplodedView& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyExplodedView& v) { return qHash(v.id); })
        .def("__repr__", [](const PyExplodedView& v) {
            return reprOf("ExplodedView", [&] { return "<ExplodedView " + u8(v.get().name) + ">"; });
        });

    bindMotion(m);
    py::class_<PyAssembly, PyDocument> cls(m, "Assembly", "An assembly document.");
    defineContext(m, cls, [](const PyAssembly& a, const py::object& object) {
        if (py::isinstance<PyComponent>(object)) {
            const auto c = object.cast<PyComponent>();
            if (c.assembly == a) {
                return c.id;
            }
        }
        throw Error("Choose a component of this assembly.");
    }, [](const PyAssembly& a, const py::object& on) {
        doc::ExternalReference ref;
        if (py::isinstance<PyFace>(on)) {
            const auto face = on.cast<PyFace>();
            if (face.document == a) {
                ref.source = face.owner;
                ref.face = face.ref;
                return ref;
            }
        } else if (py::isinstance<PySide>(on)) {
            const auto side = on.cast<PySide>();
            if (side.assembly == a && side.ref.kind == assembly::MateRef::Kind::Datum) {
                ref.source = side.ref.component;
                ref.datum = side.ref.datum;
                ref.inside = side.ref.inside;
                return ref;
            }
            if (side.assembly == a && side.ref.kind == assembly::MateRef::Kind::Plane) {
                ref.source = side.ref.component;
                ref.standard = side.ref.plane;
                return ref;
            }
        }
        throw Error("Choose a face, plane, point or coordinate system of a component in this assembly.");
    });
    cls
        .def("send_to_slicer", &sendToSlicer, "handler"_a = "",
             "Open the visible components as a temporary 3MF in a registered handler or the system default.")
        .def("motion_study", [](const PyAssembly& a, const std::string& name, double seconds, int fps) {
            assembly::MotionStudy study;
            settings(study, name, seconds, fps);
            nameIsFree(a, study.id, name);
            PyStudy s{a, study.id};
            s.save(study);
            return s;
        }, "name"_a, "seconds"_a = 5., "fps"_a = 30, "Add a named motion study to this assembly.")
        .def_property_readonly("motion_studies", [](const PyAssembly& a) {
            std::vector<PyStudy> all;
            for (const auto& s : a.assembly().model().studies) {
                all.push_back({a, s.id});
            }
            return all;
        }, "Motion studies in this assembly, including saved recordings.")
        .def(
            "linear_pattern",
            [](const PyAssembly& a, const py::object& components, const py::object& along, int count, const py::object& spacing,
               bool reverse, const py::object& skip, const std::string& name) {
                return addPattern(a, assembly::ComponentPattern::Kind::Linear, components, along, count,
                                  lengthOf(spacing, a.assembly().units()), reverse, name, skip);
            },
            "components"_a, "along"_a, "count"_a, "spacing"_a, py::kw_only(), "reverse"_a = false, "skip"_a = py::tuple(), "name"_a = "",
            "Copies of a component (or a list of them) in a row along a straight edge, a flat face's normal or \"X\", \"Y\", "
            "\"Z\", `spacing` "
            "apart. The copies follow what they copy; they can be mated to, but not moved on their own. `skip` lists copies to "
            "leave out: 1 is the first after the original.")
        .def(
            "circular_pattern",
            [](const PyAssembly& a, const py::object& components, const py::object& axis, int count, const py::object& angle,
               bool reverse, const py::object& skip, const std::string& name) {
                return addPattern(a, assembly::ComponentPattern::Kind::Circular, components, axis, count,
                                  angle.is_none() ? 0.0 : degreesOf(angle), reverse, name, skip);
            },
            "components"_a, "axis"_a, "count"_a, "angle"_a = py::none(), py::kw_only(), "reverse"_a = false, "skip"_a = py::tuple(),
            "name"_a = "",
            "Copies round an axis (a cylindrical face, a circular edge or a straight edge), `angle` degrees apart; evenly "
            "all the way round without one. `skip` as in linear_pattern().")
        .def(
            "mirror",
            [](const PyAssembly& a, const py::object& components, const py::object& plane, const std::string& name) {
                return addPattern(a, assembly::ComponentPattern::Kind::Mirror, components, plane, 2, 0.0, false, name);
            },
            "components"_a, "plane"_a, py::kw_only(), "name"_a = "",
            "A copy of each component on the other side of a plane (a flat face or a plane of the assembly). A part that "
            "is the same on both sides of one of its own planes becomes its mirror image; one that is not is turned "
            "over instead, and the pattern's message says so.")
        .def_property_readonly(
            "patterns",
            [](const PyAssembly& a) {
                std::vector<PyPattern> all;
                for (const assembly::ComponentPattern& p : a.assembly().model().patterns) {
                    all.push_back({a, p.id});
                }
                return all;
            },
            "Its component patterns and mirrors. Their copies are in `components` too, after the others.")
        .def(
            "exploded_view",
            [](const PyAssembly& a, const py::object& steps, const std::string& name) {
                assembly::ExplodedView v;
                for (const py::handle h : steps) {
                    const py::tuple t = py::reinterpret_borrow<py::object>(h).cast<py::tuple>();
                    if (t.size() != 3) {
                        throw py::type_error("a step is (components, along, distance)");
                    }
                    v.steps.push_back(explodeStep(a, t[0], t[1], t[2], false));
                }
                change(
                    a, QStringLiteral("Exploded View"),
                    [&](assembly::AssemblyModel& m) {
                        v.name = name.empty() ? assembly::explodedViewName(m) : explodedName(m, name, v.id);
                        m.explodedViews.push_back(v);
                        m.exploded = v.id;
                    },
                    stepsWork(v.id));
                return PyExplodedView{a, v.id};
            },
            "steps"_a = py::tuple(), py::kw_only(), "name"_a = "",
            "A new exploded view, shown: `steps` are (components, along, distance), each moving a component or a list "
            "of them along a straight edge, an axis, a flat face's normal or \"X\", \"Y\", \"Z\" (\"-X\": the other way), as in "
            "steps=[(lid, \"Y\", 40), ([screw, washer], \"Y\", 80)]. More can be added with add_step().")
        .def_property_readonly(
            "exploded_views",
            [](const PyAssembly& a) {
                std::vector<PyExplodedView> all;
                for (const assembly::ExplodedView& v : a.assembly().model().explodedViews) {
                    all.push_back({a, v.id});
                }
                return all;
            },
            "Its exploded views.")
        .def_property_readonly(
            "exploded",
            [](const PyAssembly& a) {
                const QUuid id = a.assembly().model().exploded;
                return id.isNull() ? py::object(py::none()) : py::cast(PyExplodedView{a, id});
            },
            "The exploded view shown, or None.")
        .def(
            "collapse",
            [](const PyAssembly& a) { change(a, QStringLiteral("Collapse"), [](assembly::AssemblyModel& m) { m.exploded = {}; }); },
            "Shows every component where its mates put it.")
        .def_property_readonly(
            "explode_lines",
            [](const PyAssembly& a) {
                py::list all;
                for (const assembly::ExplodeLine& l : a.assembly().model().explodeLines) {
                    all.append(py::make_tuple(tupleOf(l.from.XYZ()), tupleOf(l.to.XYZ())));
                }
                return all;
            },
            "The explode lines of the exploded view shown, as (from, to) points.")
        .def("insert_board", [](const PyAssembly& a, const py::object& path, const py::object& at,
                                const py::object& fixed, bool parts, double minimum, bool bottom,
                                const py::dict& heights, const py::object& models, double height,
                                bool vias, const py::object& output, int plate, const py::object& library) {
            a.assembly();
            if (!at.is_none()) pointOf(at);
            if (!fixed.is_none()) fixed.cast<bool>();
            const auto snapshot = importBoard(path, parts, minimum, bottom, heights, models, height, vias, plate, library);
            const auto file = output.is_none() ? board::newBoardFile(pathOf(path)) : pathOf(output);
            try {
                board::saveBoardPart(snapshot, file);
            } catch (const std::exception& e) {
                throw Error(e.what());
            }
            return insert(a, py::str(u8(file)), at, fixed);
        }, "path"_a, "at"_a=py::none(), "fixed"_a=py::none(), py::kw_only(), "parts"_a=true,
           "minimum_height"_a=0., "bottom_up"_a=false, "heights"_a=py::dict(), "models"_a=py::none(),
           "height"_a=2., "vias"_a=false, "output"_a=py::none(), "plate"_a=0, "library"_a=py::none(),
           "Insert a linked board as a component. Writes a new .blpart beside the board or at output. "
           "Placement and fixing follow insert(). Other options follow Part.board_from_file().")
        .def("insert", &insert, "source"_a, "at"_a = py::none(), "fixed"_a = py::none(),
             "Adds a saved part or assembly (a document or a file name). The first one is fixed. insert_many() is quicker for "
             "more than a few.")
        .def("insert_many", &insertMany, "source"_a, "places"_a, py::kw_only(), "fixed"_a = py::none(),
             "Adds a component at each of `places` in one step: points, or three rows of four numbers as Component.matrix gives. "
             "`source` is a document or file name for all of them, or a list with one for each place. Returns them in order.")
        .def("insert_electrical", [](const PyAssembly& a, std::string kind, size_t preset,
                                     std::optional<int> rows, std::optional<int> count, bool angled, py::dict sizes,
                                     py::object at, std::optional<bool> fixed) {
            const auto* family = doc::fittingFamily(q(kind));
            if (!family || preset >= family->choices.size()) throw Error("Choose a kind and preset from electrical_parts().");
            auto p = family->choices.at(preset);
            p.rows = rows.value_or(p.rows);
            p.count = count.value_or(p.count);
            p.angled = angled;
            auto& d = a.assembly();
            for (auto item : sizes) {
                auto key = q(item.first.cast<std::string>());
                if (!p.sizes.contains(key)) fail(QStringLiteral("Unknown size %1. Check electrical_parts().").arg(key));
                p.sizes[key] = key.startsWith("Wire") ? item.second.cast<double>() : lengthOf(item.second, d.units());
            }
            assembly::StandardPart part;
            part.fitting = p;
            assembly::Placement place;
            if (!at.is_none()) place.position = pointOf(at).XYZ();
            QString error;
            const auto id = assembly::insertStandardPart(d, part, {}, place, fixed, &error, assembly::IfChanged::New);
            if (id.isNull()) fail(error);
            return PyComponent{a, id};
        }, "kind"_a, "preset"_a = 0, py::kw_only(), "rows"_a = py::none(), "count"_a = py::none(),
           "angled"_a = false, "sizes"_a = py::dict(), "at"_a = py::none(), "fixed"_a = py::none(),
           "Insert an editable electrical standard part. Pick a kind and zero-based preset from electrical_parts(). "
           "Override dimensions with sizes, e.g. {'Pitch': 2.54}. Count is pins per row. Headers and sockets "
           "also take rows and angled. The generated part has Fitting dimensions and a connection or clip point.")
        .def("insert_standard", &insertStandard, "standard"_a, "size"_a = py::none(), "length"_a = py::none(), py::kw_only(),
             "hole"_a = py::none(), "near"_a = py::none(), "at"_a = py::none(), "fixed"_a = py::none(), "thread"_a = false,
             "if_changed"_a = "use",
             "Adds a standard part (\"ISO 4762\", \"socket head\" ...: see brokenliquid.standard_parts()), made as a part "
             "file in \"Standard Parts\" beside the assembly. Given the round face of a hole in a component, it is sized "
             "for the hole (unless `size` and `length` say otherwise) and mated into it from the end nearest `near`, or "
             "the upper end (a countersunk screw: the end that is countersunk). Where plates are stacked there, a screw goes in "
             "from the outside of them all, whichever hole is given. thread=True models the thread instead of a plain shank. "
             "When that file is there and was changed since it was made, it is used with a warning; if_changed=\"new\" makes "
             "another beside it, and \"replace\" makes it again, for every assembly that uses it.")
        .def("plug", [](const PyAssembly& a, const PyComponent& plug, const PyComponent& socket) {
            if (!(a == plug.assembly && a == socket.assembly)) throw Error("Choose two components of this assembly.");
            QUuid id;
            change(a, QStringLiteral("Plug"), [&](assembly::AssemblyModel& m) {
                try { id = assembly::plug(m, plug.id, socket.id); }
                catch (const std::exception& e) { throw Error(e.what()); }
            }, [&](const assembly::AssemblyModel& m) {
                const auto& mate = *m.mate(id);
                if (mate.state != assembly::MateState::Ok && mate.state != assembly::MateState::Redundant) fail(mate.message);
            });
            return PyMate{a, id};
        }, "plug"_a, "socket"_a, "Move a plug onto a matching socket. Return the single lock mate with its pin contacts.")
        .def("unplug", [](const PyAssembly& a, const PyComponent& half) {
            if (!(a == half.assembly)) throw Error("Choose a component of this assembly.");
            change(a, QStringLiteral("Unplug"), [&](assembly::AssemblyModel& m) {
                try { assembly::unplug(m, half.id); }
                catch (const std::exception& e) { throw Error(e.what()); }
            });
        }, "component"_a, "Release the connector lock and all of its pin contacts. The plug is free to move.")
        .def("mate", &addMate, "type"_a, "first"_a, "second"_a, "value"_a = py::none(), py::kw_only(), "flip"_a = py::none(),
             "aligned"_a = py::none(), "name"_a = "", "limits"_a = py::none(),
             "Joins two faces, edges or planes: \"coincident\", \"parallel\", \"perpendicular\", \"tangent\", \"concentric\", "
             "\"distance\", \"angle\" or \"lock\"; or turns and moves them together: \"gear\" (value: the two pitch "
             "diameters), \"rack_pinion\" (the pinion's pitch diameter), \"screw\" (the pitch) or \"hinge\"; or guides one "
             "along another: \"slot\" (a pin and a face of a straight slot) or \"cam\" (a face of a cam and a follower: a "
             "point, ball, roller or round edge). A distance or angle mate has a value (mate(\"distance\", a, b, 5)) or, with a hinge, "
             "keeps within `limits`, (smallest, largest). The components move the least they can.")
        .def_property_readonly("components",
                               [](const PyAssembly& a) {
                                   std::vector<PyComponent> all;
                                   for (const assembly::Component& c : a.assembly().model().components) {
                                       all.push_back({a, c.id});
                                   }
                                   return all;
                               })
        .def(
            "component",
            [](const PyAssembly& a, const std::string& name) {
                for (const assembly::Component& c : a.assembly().model().components) {
                    if (c.name == q(name)) {
                        return PyComponent{a, c.id};
                    }
                }
                throw py::key_error("there is no component '" + name + "'");
            },
            "name"_a)
        .def_property_readonly("mates",
                               [](const PyAssembly& a) {
                                   std::vector<PyMate> all;
                                   for (const assembly::Mate& mate : a.assembly().model().mates) {
                                       all.push_back({a, mate.id});
                                   }
                                   return all;
                               })
        .def("plane", [](const PyAssembly& a, const std::string& name) { return planeSide(a, QUuid(), name); }, "name"_a,
             "The assembly's \"Front\", \"Top\" or \"Right\" plane, to mate.")
        .def_property_readonly("origin", [](const PyAssembly& a) { return originSide(a, QUuid()); })
        .def_property(
            "properties", [](const PyAssembly& a) { return propertiesOf(a.assembly().model().properties); },
            [](const PyAssembly& a, const py::dict& values) {
                const std::vector<doc::CustomProperty> all = propertiesFrom(values);
                change(a, QStringLiteral("Properties"), [&](assembly::AssemblyModel& model) { model.properties = all; });
            })
        .def_property_readonly("bom_items", [](const PyAssembly& a) {
            py::list rows;
            for (const auto& item : a.assembly().model().supplies) {
                py::dict row;
                row["id"] = u8(item.id.toString(QUuid::WithoutBraces));
                row["name"] = u8(item.name);
                row["part_number"] = u8(item.partNumber);
                row["note"] = u8(item.note);
                row["quantity"] = py::cast(item.amount);
                row["unit"] = std::holds_alternative<int>(item.amount) ? "pieces" : "mm";
                rows.append(row);
            }
            return rows;
        }, "The items entered without a component file, before grouping. Lengths are in mm.")
        .def("set_bom_item",
            [](const PyAssembly& a, const std::string& name, double quantity, const std::string& unit,
               const std::string& partNumber, const std::string& note, const std::string& id) {
                assembly::BomSupply item;
                item.name = q(name).trimmed();
                item.partNumber = q(partNumber).trimmed();
                item.note = q(note);
                if (unit == "pieces") {
                    if (!(quantity >= 1 && quantity <= std::numeric_limits<int>::max()) ||
                        std::trunc(quantity) != quantity) {
                        throw Error("Enter a whole number of pieces greater than zero.");
                    }
                    item.amount = static_cast<int>(quantity);
                } else if (unit == "mm") {
                    item.amount = quantity;
                } else {
                    throw Error("Use 'pieces' or 'mm' for the quantity unit.");
                }
                if (const QString why = assembly::supplyError(item); !why.isEmpty()) {
                    fail(why);
                }
                change(a, QStringLiteral("Edit Bill of Materials"), [&](assembly::AssemblyModel& model) {
                    if (id.empty()) {
                        model.supplies.push_back(item);
                    } else {
                        item.id = QUuid::fromString(q(id));
                        const auto it = std::ranges::find(model.supplies, item.id, &assembly::BomSupply::id);
                        if (it == model.supplies.end()) {
                            throw Error("This parts list item no longer exists.");
                        }
                        *it = item;
                    }
                });
                return u8(item.id.toString(QUuid::WithoutBraces));
            },
            "name"_a, "quantity"_a = 1, py::kw_only(), "unit"_a = "pieces", "part_number"_a = "", "note"_a = "",
            "id"_a = "", "Add an item without a file and return its id. Give an id from bom_items to replace it. "
            "Use unit='mm' for a single cut or 'pieces' for a whole number.")
        .def("remove_bom_item", [](const PyAssembly& a, const std::string& id) {
            const auto key = QUuid::fromString(q(id));
            change(a, QStringLiteral("Remove Parts List Item"), [&](assembly::AssemblyModel& model) {
                if (!std::erase_if(model.supplies, [key](const auto& s) { return s.id == key; })) {
                    throw Error("This parts list item no longer exists.");
                }
            });
        }, "id"_a, "Remove an item without a file by its id in bom_items.")
        .def(
            "bom",
            [](const PyAssembly& a, bool partsOnly, bool weigh, bool boardParts) {
                py::list rows;
                for (const assembly::BomItem& item : assembly::billOfMaterials(a.assembly().model(), bomKind(partsOnly, boardParts), weigh)) {
                    py::dict row;
                    row["number"] = item.number;
                    row["part_number"] = u8(item.partNumber);
                    row["description"] = u8(item.description);
                    if (!item.maker.isEmpty()) row["maker"] = u8(item.maker);
                    row["material"] = u8(item.material);
                    row["mass"] = item.mass > 0.0 ? py::object(py::float_(item.mass)) : py::object(py::none());
                    row["unit"] = item.byLength() ? "mm" : "pieces";
                    row["quantity"] = item.byLength() ? py::cast(item.length()) : py::cast(item.quantity);
                    row["cuts"] = item.cuts;
                    row["note"] = u8(item.note);
                    row["configuration"] = u8(item.configuration);
                    row["path"] = u8(QDir::toNativeSeparators(item.file));
                    rows.append(row);
                }
                return rows;
            },
            "parts_only"_a = false, "weigh"_a = true, "board_parts"_a = false,
             "The bill of materials: a list of dictionaries (the mass of one in g, None without a material or with weigh=False). Each "
             "configuration of a part has its own row. Quantity is in pieces or mm as given by unit. "
             "Cuts are individual lengths in mm. A circuit board is one row; board_parts=True lists parts only, and what is fitted "
             "on each board after it, with the references in the note.")
        .def(
            "interference",
            [](const PyAssembly& a, const py::object& clearance, const py::object& components,
               bool showIgnored, bool threaded, bool harnessesOnly) {
                assembly::InterferenceOptions options;
                options.harnessesOnly = harnessesOnly;
                options.clearance = lengthOf(clearance, a.assembly().units());
                if (options.clearance < 0) throw Error("Clearance cannot be negative.");
                QList<QUuid> selected;
                if (!components.is_none()) {
                    const auto ids = componentIds(a, components, "Choose one or more components of this assembly.");
                    if (ids.empty()) throw Error("Choose at least one component or omit components.");
                    selected = QList<QUuid>(ids.begin(), ids.end());
                    options.againstRest = true;
                }
                const auto result = assembly::findInterferences(a.assembly().model(), selected,
                    [](int, int) { return PyErr_CheckSignals() == 0; }, true, options);
                if (PyErr_Occurred()) throw py::error_already_set();
                if (result.failed) warn(QStringLiteral("%1 pair(s) could not be compared.").arg(result.failed));
                py::list rows;
                const auto append = [&](const assembly::Interference& i) {
                    py::dict row("components"_a = py::make_tuple(PyComponent{a, i.first}, PyComponent{a, i.second}),
                                 "parts"_a = py::make_tuple(u8(i.inside.first), u8(i.inside.second)),
                                 "paths"_a = py::make_tuple(u8(i.paths.first), u8(i.paths.second)),
                                 "volume"_a = i.volume, "distance"_a = (i.gap ? i.gap->distance : 0.),
                                 "points"_a = py::none(), "reason"_a = u8(i.reason));
                    if (i.gap) row["points"] = py::make_tuple(tupleOf(i.gap->first.XYZ()), tupleOf(i.gap->second.XYZ()));
                    rows.append(row);
                };
                for (const auto& i : result.found) append(i);
                if (threaded) for (const auto& i : result.threaded) append(i);
                if (showIgnored) for (const auto& i : result.ignored) append(i);
                return rows;
            },
            py::kw_only(), "clearance"_a = 0., "components"_a = py::none(), "show_ignored"_a = false, "threaded"_a = false,
            "harnesses_only"_a = false,
            "With harnesses_only, compare only pairs involving a route, excluding its connections and clips. "
            "Find overlaps and, for a positive clearance, contacts and smaller gaps. Give components to compare them "
            "against the rest of the visible assembly. Each result gives components, inner parts and paths, volume "
            "in mm³, distance in mm, closest points in assembly coordinates (None for overlaps) and any ignored reason.")
        .def(
            "ignore_interference",
            [](const PyAssembly& a, const PyComponent& first, const PyComponent& second,
               const std::optional<std::string>& reason, const std::pair<std::string, std::string>& paths, bool overlap) {
                if (first.assembly.base != a.base || second.assembly.base != a.base) {
                    throw Error("Choose two components of this assembly.");
                }
                first.get();
                second.get();
                const auto key = assembly::fitPair({first.id, q(paths.first)}, {second.id, q(paths.second)});
                if (key.first == key.second) throw Error("Choose two different parts.");
                const auto why = reason ? q(*reason).trimmed() : QString();
                if (reason && why.isEmpty()) throw Error("Give a reason for ignoring this pair.");
                change(a, QStringLiteral("Interference exception"), [&](assembly::AssemblyModel& m) {
                    if (reason) m.ignoredFits[key] = {why, overlap};
                    else m.ignoredFits.erase(key);
                });
            },
            "first"_a, "second"_a, "reason"_a, py::kw_only(), "paths"_a = std::pair<std::string, std::string>{},
            "overlap"_a = false,
            "Ignore for the given reason that two parts are close, or restore the pair with None. They are found again "
            "when they overlap, unless overlap=True says that is meant too. For sub-assemblies pass paths from the "
            "interference result. This does not change motion checks.")
        .def(
            "interferences",
            [](const PyAssembly& a, bool threaded, bool details, bool harnessesOnly) {
                assembly::InterferenceOptions options;
                options.harnessesOnly = harnessesOnly;
                const auto r = assembly::findInterferences(a.assembly().model(), {},
                    [](int, int) { return PyErr_CheckSignals() == 0; }, true, options);
                if (PyErr_Occurred()) {
                    throw py::error_already_set();
                }
                if (r.failed > 0 &&
                    PyErr_WarnEx(PyExc_UserWarning, (std::to_string(r.failed) + " pair(s) of parts that touch could not be compared").c_str(), 2) < 0) {
                    throw py::error_already_set();
                }
                std::vector<assembly::Interference> found = r.found;
                if (threaded) {
                    found.insert(found.end(), r.threaded.begin(), r.threaded.end());
                    std::stable_sort(found.begin(), found.end(),
                                     [](const assembly::Interference& x, const assembly::Interference& y) { return x.volume > y.volume; });
                }
                py::list all;
                const auto named = [&a](const QUuid& id, const QString& inside) {
                    const QString own = a.assembly().model().component(id)->name;
                    return u8(inside.isEmpty() ? own : own + QLatin1Char('/') + inside);
                };
                for (const assembly::Interference& i : found) {
                    if (!details) {
                        all.append(py::make_tuple(PyComponent{a, i.first}, PyComponent{a, i.second}, i.volume));
                        continue;
                    }
                    py::list clashes;
                    for (TopExp_Explorer s(i.shape, TopAbs_SOLID); s.More(); s.Next()) {
                        const kernel::MassProperties p = kernel::massProperties(s.Current(), 1.0);
                        Bnd_Box box;
                        BRepBndLib::AddOptimal(s.Current(), box, false, false);
                        const gp_XYZ size = box.IsVoid() ? gp_XYZ() : box.CornerMax().XYZ() - box.CornerMin().XYZ();
                        clashes.append(py::dict("volume"_a = p.volume, "center"_a = tupleOf(p.centre.XYZ()), "size"_a = tupleOf(size)));
                    }
                    all.append(py::dict("components"_a = py::make_tuple(PyComponent{a, i.first}, PyComponent{a, i.second}),
                                        "parts"_a = py::make_tuple(named(i.first, i.inside.first), named(i.second, i.inside.second)),
                                        "volume"_a = i.volume, "clashes"_a = clashes));
                }
                return all;
            },
            py::kw_only(), "threaded"_a = false, "details"_a = false, "harnesses_only"_a = false,
            "Use harnesses_only to check routes against other parts, excluding their connections and clips. "
            "Where components run into each other: (component, component, mm³), the largest first. The parts of sub-assemblies "
            "are compared one by one, with each other too: two of one sub-assembly are given as that sub-assembly twice. "
            "details=True gives dictionaries that name the parts: {\"components\", \"parts\": (\"arm<1>/bolt<2>\", ...), "
            "\"volume\", \"clashes\": [{\"volume\", \"center\", \"size\"} of each place they overlap]}. A screw in a tapped hole or nut of its size shares "
            "the volume of the thread with it: such threaded fits are left out unless threaded=True.")
        .def(
            "mass_properties",
            [](const PyAssembly& a) {
                const assembly::MassSummary s = assembly::massOf(a.assembly().model());
                py::dict d;
                d["volume"] = s.volume;
                d["area"] = s.area;
                d["mass"] = s.weighed() ? py::object(py::float_(s.mass)) : py::object(py::none());
                d["center"] = tupleOf((s.weighed() ? s.centreOfMass : s.centreOfVolume).XYZ());
                d["inertia"] = s.weighed() ? rowsOf(s.inertia) : py::object(py::none());
                d["hidden"] = s.hidden;
                return d;
            },
            "{\"volume\": mm³, \"area\": mm², \"mass\": g (None if a part has no material), \"center\": (x, y, z), \"inertia\": "
            "three rows of the tensor about the centre of mass along the axes, g·mm² (None as the mass), \"hidden\": how many "
            "components are hidden}. Hidden components count, as in the parts list; suppressed ones do not.")
        .def("share", [](const PyAssembly& self, const py::object& path) {
            exchange::Shared shared;
            const auto error = exchange::share(self.assembly().model(), outputPath(path), &shared);
            if (!error.isEmpty()) {
                fail(error);
            }
            return withCounts(sharedDict(outputPath(path), shared), self.assembly().model());
        }, "path"_a, "Save visible bodies and appearances with component placements in a local .blview file for the browser. An "
           "exploded view shown is shared as it is. Returns what is in it: {\"path\", \"bodies\", \"shapes\": different ones among "
           "them, each stored once, \"components\", \"hidden\" and \"suppressed\": left out}.")
        .def("export", &exportTo, "path"_a, "quality"_a = "", "tolerance"_a = py::none(), py::kw_only(), "exploded"_a = false,
             "at_origin"_a = false, "board_parts"_a = true, "copper"_a = false, "plated"_a = true, "min_height"_a = 0.0,
             "For boards, board_parts, copper, plated and min_height work as in Board.export for 3D files. "
             "Writes what is visible as .step, .iges, .brep, .stl, .obj, .glb or .3mf; or as .urdf for robot simulators, "
             "with a link for each component, joints from the mates and the meshes in a folder beside it (warnings "
             "say what it could not keep). Components are where their mates put them; with exploded=True where the exploded view "
             "shown has them. at_origin=True moves the whole to the origin, for a mesh of a model far from it. Returns what was "
             "written: {\"path\", \"bodies\", \"shapes\": different ones among them, \"triangles\" of a mesh, \"positions\": "
             "\"assembled\" or \"exploded\", \"moved\": (x, y, z) with at_origin, \"components\", \"hidden\" and \"suppressed\": left "
             "out}.");
}

} // namespace bl::python
