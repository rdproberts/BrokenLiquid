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
#include <QColor>
#include <QString>
#include <QUuid>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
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

struct Apart;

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
    QString configuration; // empty follows the active row in the file
    // A sub-assembly: its own mates let its parts move here too, instead of holding them as its file has them.
    bool flexible = false;
    std::map<QUuid, Placement> inside; // flexible: where those of its components are that can move, in its coordinates

    // Filled by the rebuild.
    std::shared_ptr<const doc::PartModel> part; // built; shared by every component of the same file
    std::shared_ptr<const doc::PartModel> opened; // as its file has it: `part` may follow other components
    // A sub-assembly's own components and mates; `part` is then all of it as one (SubAssembly.h).
    std::shared_ptr<const AssemblyModel> assembly;
    std::shared_ptr<const AssemblyModel> rigid; // flexible: that as its file has it; `opened` is it as one part
    ComponentState state = ComponentState::Ok;
    QString message; // why it is missing or failed, or what is missing in a sub-assembly
    QString instead; // its file was gone and `file` was found in its place: which, and why that one. Told until
                     // the assembly is opened again
    int freedom = 6; // degrees of freedom the mates leave (0 for fixed components)
    // A copy a component pattern made (not stored; made again by every rebuild, with the same id).
    QUuid pattern;    // null: the user's own component
    QUuid seed;       // what it is a copy of
    int copy = 0;     // 1, 2, ...: how many steps from the seed
    gp_Trsf turnOver; // a mirrored copy: the mirror in the part's own plane that makes its placement a turn
    gp_Vec exploded;  // how far the exploded view shown moves it (it is shown at placement + exploded)
    std::shared_ptr<const Apart> apart; // the exploded view shown moves parts of this sub-assembly; null: none
    gp_Vec turned;    // how far the last solve turned it: radians about the assembly's axes, whole turns counted

    bool isCopy() const { return !pattern.isNull(); }
    // Where it is shown: its placement, moved by the exploded view.
    gp_Trsf shown() const {
        gp_Trsf t = placement.trsf();
        if (exploded.SquareMagnitude() > 0.0) {
            gp_Trsf move;
            move.SetTranslation(exploded);
            t.PreMultiply(move);
        }
        return t;
    }
    // What is shown there: `part`, or that with its parts moved.
    const std::shared_ptr<const doc::PartModel>& shownPart() const;
};

// A sub-assembly whose parts an exploded view has moved.
struct Apart {
    std::shared_ptr<const doc::PartModel> from;    // Component::part it was made for
    std::shared_ptr<const AssemblyModel> assembly; // Component::assembly with Component::exploded of those moved
    std::shared_ptr<const doc::PartModel> part;    // as one part
};
inline const std::shared_ptr<const doc::PartModel>& Component::shownPart() const { return apart ? apart->part : part; }

// One side of a mate: a face or edge of a component, one of its standard planes or its origin; with
// no component, the assembly's own planes and origin.
struct MateRef {
    enum class Kind { Face, Edge, Plane, Origin, Component, Datum };
    Kind kind = Kind::Face;
    QUuid component; // null: the assembly itself
    kernel::FaceRef face;
    kernel::EdgeRef edge;
    int plane = 0; // Plane: 0 Front, 1 Top, 2 Right
    doc::DatumRef datum;
    std::vector<doc::ExternalReference::Step> inside; // from the outermost sub-assembly to the part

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
    double value = 0.0; // Distance: mm; Angle: degrees; Gear, RackPinion: pitch diameter, mm; Screw: pitch, mm a turn
    double value2 = 0.0; // Gear: the second's pitch diameter
    // Distance, Angle, Hinge: kept between these (mm, degrees) instead of at `value`.
    bool limited = false;
    double minimum = 0.0, maximum = 0.0;
    // Lock: where the second component sits in the first one's coordinates. Hinge: the same, as it
    // was made; its angle is counted from there.
    Placement lock;
    bool suppressed = false;
    // In a connector lock each pair names the touching pins of the first and second reference.
    std::vector<std::pair<QString, QString>> contacts;

    // Filled by the rebuild.
    MateState state = MateState::Ok;
    QString message; // what is wrong, or a warning (a reference that had to be repaired)
    bool warning = false;
    // Only on the working copy during a motion study: the angle a motor turns it to (degrees), and for
    // an angle mate how far it has turned (solver::Mate::turned).
    std::optional<double> drivenTurn;
    std::optional<std::pair<double, gp_XYZ>> turned;
    QString fights; // why it is left out: it pulls a part made in place off what that was made on
    // What each side was last found to be: looked up again only when the side or its part changed
    // (dragging solves the mates again for every frame).
    std::array<std::shared_ptr<const ResolvedRef>, 2> resolved;
};

// Copies of components in a row, round an axis or mirrored about a plane (PLAN.md 12.1). The copies
// are components of the model that the rebuild makes and places from their seeds; they can be mated
// to, and are counted, exported and checked like the others, but not moved on their own.
//
// A placement cannot mirror, so a mirrored copy is the same part turned: its mirror image when the
// part is the same on both sides of one of its own planes (most are), turned over when it is not.
constexpr int kMaxPatternCount = 1000; // of each component, the one there is counted
struct ComponentPattern {
    enum class Kind { Linear, Circular, Mirror };
    QUuid id = QUuid::createUuid();
    QString name; // "ComponentPattern1"
    Kind kind = Kind::Linear;
    std::vector<QUuid> seeds;
    // Linear: along a straight edge, an axis or a plane's normal; Circular: round an axis (a
    // cylindrical face, a circular edge or a straight edge); Mirror: a flat face or a plane. Of a
    // component or the assembly's own.
    MateRef direction;
    bool reverse = false;
    int count = 2;         // with the seeds (always 2 for Mirror)
    double spacing = 20.0; // Linear: mm from one copy to the next; Circular: degrees (0: evenly round)
    bool suppressed = false;
    // Copies left out: which one (1 is the first after the seed), of one seed or (null) of all.
    struct Skip {
        int copy = 0;
        QUuid seed;
        bool operator==(const Skip&) const = default;
    };
    std::vector<Skip> skip;
    bool skips(const QUuid& seed, int copy) const;
    void leaveOut(const QUuid& seed, int copy);
    // Copies hidden while what they copy is shown, or the other way round; the others go with it.
    struct Look {
        int copy = 0;
        QUuid seed;
        bool hidden = false;
        bool operator==(const Look&) const = default;
    };
    std::vector<Look> looks;
    bool hides(const Component& seed, int copy) const;

    // Filled by the rebuild.
    QString message; // why it made no copies, or which mirrored copies are turned over instead

    bool sameInput(const ComponentPattern& o) const {
        return id == o.id && name == o.name && kind == o.kind && seeds == o.seeds && direction == o.direction &&
               reverse == o.reverse && count == o.count && spacing == o.spacing && suppressed == o.suppressed && skip == o.skip &&
               looks == o.looks;
    }
};

// An exploded view (PLAN.md 12.1): the components moved apart, step by step, to show how they go
// together. Only where they are shown changes: their placements and mates stay as they are, so
// collapsing it puts everything back. One exploded view of an assembly is shown at a time, or none.
struct ExplodeStep {
    std::vector<QUuid> components;
    std::vector<std::pair<QUuid, QUuid>> inside; // a sub-assembly, and the one of its components to move
    // Along a straight edge, an axis or a flat face's normal, of a component or the assembly's own.
    MateRef direction;
    bool reverse = false;
    double distance = 50.0; // mm

    bool empty() const { return components.empty() && inside.empty(); }
    bool operator==(const ExplodeStep&) const = default;
};

struct ExplodedView {
    QUuid id = QUuid::createUuid();
    QString name; // "Exploded View1"
    std::vector<ExplodeStep> steps; // in order: a later step moves what earlier ones moved further
    bool lines = true;              // explode lines from where each component was to where it is shown

    // Filled by the rebuild.
    QString message; // the steps that moved nothing, and why

    bool sameInput(const ExplodedView& o) const {
        return id == o.id && name == o.name && steps == o.steps && lines == o.lines;
    }
};

// An explode line: where a component's middle was before a step and where the step put it.
struct ExplodeLine {
    gp_Pnt from;
    gp_Pnt to;
    QUuid component;
    bool isCable = false; // part of a cable while a motion study plays (CableMotion.h)
    std::optional<QColor> colour; // of that cable
    bool operator==(const ExplodeLine& o) const {
        return from.IsEqual(o.from, 1e-9) && to.IsEqual(o.to, 1e-9) && isCable == o.isCable && colour == o.colour;
    }
};

struct Motor {
    QUuid mate;
    // Speed from a starting value, or a table of (second, value), or a formula in t.
    double speed = 0, start = 0;
    std::vector<std::pair<double, double>> keys;
    bool smooth = false;
    QString expression;

    bool operator==(const Motor&) const = default;
};

struct MotionFrame {
    double time = 0;
    std::vector<Placement> poses;
    bool contact = false;
    std::vector<Placement> inside; // of Recording::inside, in the sub-assembly's coordinates
    std::vector<gp_XYZ> turned; // how far each has turned since the start: radians about the assembly's axes, turns counted
};

struct Recording {
    std::vector<QUuid> components; // column order in every frame
    std::vector<std::pair<QUuid, QUuid>> inside; // a flexible sub-assembly and one of its components that moves
    std::vector<MotionFrame> frames;
    QString stopped; // the first unreachable frame and why
    QString notes;   // motors that their mates' limits held back, and from when
    // What it was made from, to tell when that has changed: the mates and components, where each component
    // stood, and each one's volume and its centre.
    QByteArray made; // empty: not known (recorded before this was kept)
    std::vector<Placement> stood;
    std::vector<std::array<double, 4>> parts;
    std::vector<std::array<double, 2>> shapes; // a measure of where each one's edges run; empty: not known
};

struct MotionStudy {
    QUuid id = QUuid::createUuid();
    QString name;
    double seconds = 5;
    int fps = 30;
    std::vector<Motor> motors;
    std::vector<QUuid> solids; // check contact between these components
    std::shared_ptr<const Recording> result; // shared by undo records and the playback view

    bool operator==(const MotionStudy&) const = default;
};

// A part made in place as it was last made, and what it was made from (Context.h).
struct ContextBuild {
    struct Source {
        QUuid component;
        std::shared_ptr<const doc::PartModel> part;
        Placement placement; // seen from the part made
        QString name;

        bool operator==(const Source& other) const; // places a nanometre apart are the same
    };
    std::shared_ptr<const doc::PartModel> from, made;
    std::vector<Source> sources;
};

// A purchase without a component file. A length is one cut in millimetres.
struct BomSupply {
    QUuid id = QUuid::createUuid();
    QString name, partNumber, note;
    std::variant<int, double> amount = 1; // pieces or millimetres

    bool operator==(const BomSupply&) const = default;
};

// Id of a top-level component and, for a part in a sub-assembly, its occurrence path.
using FitTarget = std::pair<QUuid, QString>;
using FitPair = std::pair<FitTarget, FitTarget>;
inline FitPair fitPair(FitTarget a, FitTarget b) { return a < b ? FitPair{a, b} : FitPair{b, a}; }
// Two parts that are meant to be close. When they run into each other it is found all the same,
// unless that is meant as well (a press fit).
struct FitException {
    QString reason;
    bool overlap = false;
    bool operator==(const FitException&) const = default;
};

struct AssemblyModel {
    doc::Scene scene;
    QUuid fileId = QUuid::createUuid();
    std::vector<Component> components; // the copies of patterns last
    std::vector<Mate> mates;
    std::vector<ComponentPattern> patterns;
    std::vector<ExplodedView> explodedViews;
    std::vector<MotionStudy> studies;
    std::vector<BomSupply> supplies;
    std::map<FitPair, FitException> ignoredFits; // independent of component names
    QUuid exploded; // the exploded view shown; null: none (everything where its mates put it)
    // Filled by the rebuild: the explode lines of the exploded view shown, when it has them.
    std::vector<ExplodeLine> explodeLines;
    std::map<QUuid, std::shared_ptr<const ContextBuild>> contextBuilds; // by component
    Units units;
    std::vector<doc::CustomProperty> properties;
    // What add-ons stored in the file; kept unchanged for when the add-on is there (ADR 0009).
    std::string addonData;
    std::vector<std::pair<QString, QByteArray>> addonFiles;

    const Component* component(const QUuid& id) const;
    Component* component(const QUuid& id);
    const Mate* mate(const QUuid& id) const;
    Mate* mate(const QUuid& id);
    const ComponentPattern* pattern(const QUuid& id) const;
    ComponentPattern* pattern(const QUuid& id);
    const ExplodedView* explodedView(const QUuid& id) const;
    ExplodedView* explodedView(const QUuid& id);
};

// Whether two models are made of the same (what the rebuild fills in is not compared).
bool sameInput(const AssemblyModel& a, const AssemblyModel& b);

// "Bracket<3>": the file's name with the first number no component of the model uses yet.
QString componentName(const AssemblyModel& model, const QString& file);
// The same for a name of its own ("ISO 4762 M6x20").
QString numberedName(const AssemblyModel& model, const QString& base);
// "Concentric2": the type's name with the first number no mate uses yet.
QString mateName(const AssemblyModel& model, MateType type);
// "ComponentPattern1", likewise.
QString patternName(const AssemblyModel& model);
// "Exploded View1", likewise.
QString explodedViewName(const AssemblyModel& model);

// Whether another component than `own` has the name.
bool nameTaken(const AssemblyModel& model, const QString& name, const QUuid& own = {});

// Hides (true) or shows (false) components. Copies a pattern makes that are not named go with what they copy.
void setHidden(AssemblyModel& model, const std::map<QUuid, bool>& hidden);

// Deletes the components with the mates to them and the copies patterns make of them; a pattern left
// with nothing to copy goes too. A copy a pattern makes is left out of the pattern from then on.
// Returns how many mates went.
int deleteComponents(AssemblyModel& model, const std::vector<QUuid>& ids);
// Deletes a pattern, its copies and the mates to them; how many mates went.
int deletePattern(AssemblyModel& model, const QUuid& id);
// Deletes mates and the motors that drove them.
void deleteMates(AssemblyModel& model, const std::vector<QUuid>& ids);
// Whether a mate that works joins the component to anything: it may still be free every way (a chain's end).
bool isMated(const AssemblyModel& model, const QUuid& component);
// Removes motors whose mate is gone (with the recording they made).
void dropLostMotors(AssemblyModel& model);

} // namespace bl::assembly
