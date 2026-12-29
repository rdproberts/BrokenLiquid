#pragma once

#include "assembly/AssemblyModel.h"
#include "doc/PartModel.h"

#include <QString>
#include <QStringList>
#include <gp_Ax1.hxx>
#include <gp_Pnt.hxx>
#include <optional>
#include <vector>

namespace bl::assembly {

// Standard parts (PLAN.md 12.1): ISO and ANSI screws, nuts, washers, dowel pins and ball bearings,
// made on demand from the dimensions in their standards, not downloaded. Each is a part of ordinary
// features (a revolved profile, a hexagon extruded, a socket cut), so it opens and changes like any
// other; its part number and description are custom properties and its material is steel. The
// part's axis is Z: a screw's head sits on the XY plane with its shank down -Z, a nut, washer or
// bearing stands on the XY plane, a dowel pin is centred on it.

enum class StandardKind { HexBolt, SocketScrew, CountersunkScrew, HexNut, Washer, DowelPin, BallBearing };

struct StandardFamily {
    QString id;   // "ISO 4762": what scripts pass
    QString name; // "Socket head cap screw"
    StandardKind kind = StandardKind::HexBolt;
    bool inch = false;
    QStringList sizes; // "M6", "1/4-20", "6204"

    bool hasLength() const {
        return kind == StandardKind::HexBolt || kind == StandardKind::SocketScrew ||
               kind == StandardKind::CountersunkScrew || kind == StandardKind::DowelPin;
    }
    bool threaded() const {
        return kind != StandardKind::Washer && kind != StandardKind::DowelPin &&
               kind != StandardKind::BallBearing;
    }
    // The usual lengths of a size, in mm, shortest first (none without a length).
    std::vector<double> lengths(const QString& size) const;
    // A length's name: "20", or "3/4" for inch parts.
    QString lengthName(double mm) const;
    // The nominal diameter of a size in mm (a bearing's bore).
    double diameter(const QString& size) const;
};

const std::vector<StandardFamily>& standardFamilies();
// By its id ("ISO 4762"), its name ("Socket head cap screw", also partly: "socket") or null.
const StandardFamily* standardFamily(const QString& idOrName);

struct StandardPart {
    QString family; // a family's id
    QString size;
    double length = 0.0;         // mm, for screws and pins: one of the family's lengths or any other
    bool modelledThread = false; // a thread in the shape; otherwise plain at the major diameter
    std::optional<doc::Fitting> fitting;

    bool operator==(const StandardPart&) const = default;
};

// "ISO 4762 M6x20", "ASME B18.2.2 1/4-20".
QString standardPartName(const StandardPart& part);

// The part as features, built, in steel, with its name as part number; nullopt with `error` for
// an unknown family or size, a length the part cannot have, or a feature that fails.
std::optional<doc::PartModel> standardPart(const StandardPart& part, QString* error = nullptr);

// Where an assembly keeps its standard parts: "Standard Parts" beside its file, or in the user's
// data folder while it has none.
QString standardPartsFolder(const QString& assemblyFile);

// The part's file in `folder`, saved there the first time and used from then on; empty with `error`
// if it cannot be made or saved.
QString standardPartFile(const StandardPart& part, const QString& folder, QString* error = nullptr);

// The size of `family` that fits a round hole: a tapped hole's thread (`tapped`, mm), or the
// largest size whose diameter passes through a plain hole of `diameter` mm. Nullopt if none fits.
std::optional<QString> sizeForHole(const StandardFamily& family, double diameter, double tapped = 0.0);

// The shortest usual length of `size` that is at least `wanted` mm (the longest one if none is).
double lengthAtLeast(const StandardFamily& family, const QString& size, double wanted);

// The longest length in the standards' series, also below the usual ones of `size`, that is at most
// `room` mm (the shortest such a part can have if none is).
double longestWithin(const StandardFamily& family, const QString& size, double room);

// The threads a part is known to have: its own, and those of a standard screw or nut that is plain
// at its thread's diameter (told by its part number).
std::vector<doc::BuiltThread> knownThreads(const doc::PartModel& part);

// A round hole in a component, as a standard part going into it sees it.
struct HoleFit {
    gp_Ax1 axis;                 // in the assembly: on the hole's axis at its entry, pointing out of it
    double diameter = 0.0;       // mm: of the hole itself, where a counterbore or countersink leads to it
    double tapped = 0.0;         // mm: its thread's major diameter, when it is tapped
    double depth = 0.0;          // mm: from end to end, a chamfer or countersink included
    double room = 0.0;           // mm a screw can go in from the entry before it meets material; infinite if none
    double stack = 0.0;          // mm: from the entry to the far end of all the holes in line, of other components too
    double threadAt = 0.0;       // mm: from the entry to a thread further on in the stack ...
    double thread = 0.0;         // ... and its major diameter; 0 when none of the others is tapped
    double sinkDiameter = 0.0;   // mm: a countersink's at the entry, if it has one ...
    double sinkSlope = 0.0;      // ... and how much its radius grows per mm
    bool shoulder = false;       // `axis` is at the shoulder at the far end instead: a bearing's seat
    MateRef bore;                // the hole's cylinder
    std::optional<MateRef> seat; // the flat face round it at the entry (a counterbore's floor), or the shoulder
};

// The hole `picked` (a cylindrical face of a component) is part of, entered from the end nearest
// `near` (in the assembly), or else from its upper end (+Y, or +Z for a hole lying down), but not
// from a closed end; nullopt with `error` if it is not the face of a hole. A counterbore or
// countersink stands for the hole it is for, except for a bearing (`forWhat`), which goes into the
// cylinder picked, down to its shoulder. A countersunk screw goes in where the hole is countersunk.
// Where other components with holes for the same screw lie on that end, a screw goes in from the
// outermost of them: the hole given back is that one's.
std::optional<HoleFit> holeAt(const AssemblyModel& model, const MateRef& picked,
                              const std::optional<gp_Pnt>& near, QString* error = nullptr,
                              StandardKind forWhat = StandardKind::SocketScrew);

// The size (or the one `given`) and length (for screws and pins) of `family` for `hole`: a screw
// through plain holes long enough for all that is stacked there and a nut; into a tapped one, there or
// further on, one and a half times its diameter; never longer than there is room for.
std::optional<StandardPart> partForHole(const StandardFamily& family, const HoleFit& hole, const QString& given = {});

// Puts `component` (a standard part of `family`, built in `part`) in `hole`: placed there, with a
// concentric mate and a coincident one on its seat. A screw's head and a nut, washer or bearing sit
// on the seat; a countersunk screw's head and a pin are flush with it. The mates are added to
// `model`, which must have the hole's component built.
void fitInHole(AssemblyModel& model, const QUuid& component, const doc::PartModel& part,
               const StandardFamily& family, const HoleFit& hole);

class AssemblyDocument;

// Adds `part` to `document` as one undo step ("Insert Standard Part"): its file made in the
// assembly's standard parts folder, the component placed at `at`, or fitted into `hole`. Fixed if
// `fixed` says so, or if it is the first component. The new component's id; null with `error`.
// `changed`: what to do when that file is there and is not the standard's shape any more. It can be used as it is (the
// component then says so in `instead`), left alone for a new file beside it ("ISO 4762 M6 x 20 (2)"), or made again, for
// every assembly that uses it.
enum class IfChanged { Use, New, Replace };
QUuid insertStandardPart(AssemblyDocument& document, const StandardPart& part,
                         const std::optional<HoleFit>& hole, const Placement& at = {},
                         std::optional<bool> fixed = std::nullopt, QString* error = nullptr,
                         IfChanged changed = IfChanged::Use);
// How the file that is there for `part` differs from the standard; empty if it does not, or there is none.
QString changedStandardPart(AssemblyDocument& document, const StandardPart& part);

} // namespace bl::assembly
