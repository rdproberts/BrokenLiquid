#pragma once

// The assembly model (PLAN.md 6.8): components that place part files in the assembly, and the mates
// between them. Like PartModel it is a plain value: the document keeps copies for undo, and the
// rebuild (AssemblyRebuild.h) fills in what it works out (the parts, where floating components end
// up, how much freedom they have, which mates hold).

#include "assembly/MateSolver.h"
#include "core/Units.h"
#include "doc/PartModel.h"
#include "kernel/Naming.h"

#include <gp_Quaternion.hxx>
#include <gp_Trsf.hxx>
#include <gp_XYZ.hxx>

#include <QByteArray>
#include <QString>
#include <QUuid>

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bl::assembly {

// Where a component sits: its part's point p is at rotation * p + position.
struct Placement {
    gp_XYZ position{0.0, 0.0, 0.0};
    gp_Quaternion rotation; // identity

    gp_Trsf trsf() const;
    static Placement of(const gp_Trsf& trsf); // rotation and translation only
    bool operator==(const Placement& other) const;
};

enum class ComponentState {
    Ok,
    Missing, // the file is not where the assembly says and was not found by its id
    Failed,  // the file is there but could not be opened
};

struct AssemblyModel;

struct Component {
    QUuid id = QUuid::createUuid();
    QString name; // "Bracket<1>"
    QString file; // absolute path of the part file, or of an assembly file (a sub-assembly)
    QUuid fileId; // that file's id (finds the file after it moved); null until first loaded
    Placement placement;
    bool fixed = false;       // never moved by mates or dragging
    bool hidden = false;
    bool suppressed = false;  // left out: not shown, not solved, its mates are suppressed with it
    bool transparent = false;

    // Filled by the rebuild.
    std::shared_ptr<const doc::PartModel> part; // built; shared by every component of the same file
    // A sub-assembly's own components and mates; `part` is then all of it as one (SubAssembly.h).
    std::shared_ptr<const AssemblyModel> assembly;
    ComponentState state = ComponentState::Ok;
    QString message; // why it is missing or failed, or what is missing in a sub-assembly
    int freedom = 6; // degrees of freedom the mates leave (0 for fixed components)
};

// One side of a mate: a face or edge of a component, one of its standard planes or its origin; with
// no component, the assembly's own planes and origin.
struct MateRef {
    enum class Kind { Face, Edge, Plane, Origin, Component };
    Kind kind = Kind::Face;
    QUuid component; // null: the assembly itself
    kernel::FaceRef face;
    kernel::EdgeRef edge;
    int plane = 0; // Plane: 0 Front, 1 Top, 2 Right

    bool operator==(const MateRef&) const = default;
};

struct ResolvedRef; // MateGeometry.h

enum class MateState {
    Ok,
    Redundant,   // holds, but adds nothing: the other mates already fix what it would
    Conflicting, // cannot hold with the others; not applied
    Unsupported, // the mate type does not join these two kinds of geometry
    Broken,      // a referenced face, edge or component is gone
    Suppressed,  // by the user, or because one of its components is suppressed
};
const char* mateStateName(MateState state);

struct Mate {
    QUuid id = QUuid::createUuid();
    QString name; // "Coincident1"
    MateType type = MateType::Coincident;
    std::array<MateRef, 2> refs;
    Alignment alignment = Alignment::Aligned;
    bool flip = false;
    double value = 0.0; // Distance: mm; Angle: degrees
    // Lock: where the second component sits in the first one's coordinates.
    Placement lock;
    bool suppressed = false;

    // Filled by the rebuild.
    MateState state = MateState::Ok;
    QString message; // what is wrong, or a warning (a reference that had to be repaired)
    bool warning = false;
    // What each side was last found to be: looked up again only when the side or its part changed
    // (dragging solves the mates again for every frame).
    std::array<std::shared_ptr<const ResolvedRef>, 2> resolved;
};

struct AssemblyModel {
    QUuid fileId = QUuid::createUuid();
    std::vector<Component> components;
    std::vector<Mate> mates;
    Units units;
    std::vector<doc::CustomProperty> properties;
    // What add-ons stored in the file; kept unchanged for when the add-on is there (ADR 0009).
    std::string addonData;
    std::vector<std::pair<QString, QByteArray>> addonFiles;

    const Component* component(const QUuid& id) const;
    Component* component(const QUuid& id);
    const Mate* mate(const QUuid& id) const;
    Mate* mate(const QUuid& id);
};

// Whether two models are made of the same (what the rebuild fills in is not compared).
bool sameInput(const AssemblyModel& a, const AssemblyModel& b);

// "Bracket<3>": the file's name with the first number no component of the model uses yet.
QString componentName(const AssemblyModel& model, const QString& file);
// "Concentric2": the type's name with the first number no mate uses yet.
QString mateName(const AssemblyModel& model, MateType type);

} // namespace bl::assembly
