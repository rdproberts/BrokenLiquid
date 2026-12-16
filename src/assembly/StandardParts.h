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

// A round hole in a component, as a standard part going into it sees it.
struct HoleFit {
    gp_Ax1 axis;                 // in the assembly: on the hole's axis at its entry, pointing out of it
    double diameter = 0.0;       // mm: the narrowest of its coaxial cylinders (a counterbore's hole)
    double tapped = 0.0;         // mm: its thread's major diameter, when it is tapped
    double depth = 0.0;          // mm: how long the narrowest cylinder is
    MateRef bore;                // that cylinder
    std::optional<MateRef> seat; // the flat face round it at the entry (a counterbore's floor)
};

// The hole `picked` (a cylindrical face of a component) is part of, entered from the end nearest
// `near` (in the assembly), or else from its upper end (+Y, or +Z for a hole lying down); nullopt
// with `error` if it is not the face of a hole.
std::optional<HoleFit> holeAt(const AssemblyModel& model, const MateRef& picked,
                              const std::optional<gp_Pnt>& near, QString* error = nullptr);

// The size and length (for screws and pins) of `family` for `hole`: a screw through a plain hole
// long enough for a nut; into a tapped one, one and a half times its diameter.
std::optional<StandardPart> partForHole(const StandardFamily& family, const HoleFit& hole);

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
QUuid insertStandardPart(AssemblyDocument& document, const StandardPart& part,
                         const std::optional<HoleFit>& hole, const Placement& at = {},
                         std::optional<bool> fixed = std::nullopt, QString* error = nullptr);

} // namespace bl::assembly
