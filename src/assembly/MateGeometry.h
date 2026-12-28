#pragma once

// From what a mate references (a face, an edge, a standard plane) to the simple geometry the mate
// solver works on, in the component's own part coordinates.

#include "assembly/AssemblyModel.h"
#include "assembly/MateSolver.h"

#include <TopoDS_Shape.hxx>

#include <QString>

#include <array>

#include <memory>
#include <optional>
#include <vector>

namespace bl::assembly {

struct MateGeometry {
    std::optional<solver::Primitive> primitive; // nullopt: the reference is gone or cannot be mated
    kernel::RefStatus status = kernel::RefStatus::Exact;
    QString why; // when there is no primitive, or the reference had to be repaired
};

// `part` is the component's built part; null for the assembly's own planes and origin.
MateGeometry mateGeometry(const MateRef& ref, const doc::PartModel* part);
// An axis is the normal of the sketch plane. A point keeps the component's orientation.
std::optional<gp_Ax3> datumAxes(const doc::PartModel& part, const doc::DatumRef& ref);

// A side of a mate as it was found in a part.
struct ResolvedRef {
    MateRef ref;
    std::shared_ptr<const doc::PartModel> part;
    MateGeometry geometry;
    mutable std::optional<MateGeometry> slot, cam; // its face as a slot's or a cam's, found when first asked
};
// mateGeometry() of side `side` of the mate, kept in the mate until that side or `part` is another.
const MateGeometry& resolvedGeometry(Mate& mate, size_t side, const std::shared_ptr<const doc::PartModel>& part);

// A face of a slot or of a cam (`type` Slot or Cam) as the slot or cam it belongs to, found from the
// faces round it (Kind::Slot or Kind::Cam); no primitive, with why, when it is not one.
MateGeometry mechanismGeometry(const MateRef& ref, const doc::PartModel* part, MateType type);
// The same for a Slot or Cam mate's side, kept with it as resolvedGeometry() keeps its geometry.
const MateGeometry& resolvedMechanism(Mate& mate, size_t side, const std::shared_ptr<const doc::PartModel>& part);
// Which side of a Slot or Cam mate is the slot or the cam, from each side's plain geometry and its
// geometry as one (`as`): the one that is; when both could be, a slot's flat side or a cam's face
// that could not follow it, else the second for a slot and the first for a cam. -1 when neither is.
int mechanismSide(MateType type, const std::array<const MateGeometry*, 2>& plain, const std::array<const MateGeometry*, 2>& as);

// A reference to a face or edge of the component's part (`sub` in part coordinates, as the part's
// bodies have it); nullopt for anything else.
std::optional<MateRef> referenceTo(const Component& component, const TopoDS_Shape& sub);
// The face or edge `ref` stands for, in part coordinates; null for planes, origins and lost references.
TopoDS_Shape referencedShape(const MateRef& ref, const doc::PartModel* part);

// The mate types that join these two kinds of geometry, the one most likely meant first.
std::vector<MateType> matesFor(solver::Primitive::Kind first, solver::Primitive::Kind second);
// The same for two picked faces or edges, with slots and cams when the faces belong to one.
std::vector<MateType> matesFor(const AssemblyModel& model, const MateRef& first, const MateRef& second);
// The distance (mm) or angle (degrees) between the two sides of a Distance or Angle mate where the
// components sit now, or how far a Hinge has turned from where it was made (degrees, round the first
// side's axis); nullopt when there is none to measure.
std::optional<double> measured(const AssemblyModel& model, const Mate& mate);
// The values a mate of its type starts with, from its sides where the components sit: a distance's
// or angle's measure, the pitch diameters of gears and of a pinion from their round faces or edges,
// a screw's pitch from the metric thread nearest its diameter, a hinge's limits a quarter turn
// either way.
void startValues(const AssemblyModel& model, Mate& mate);
// Lock, Hinge: where the second component sits in the first one's coordinates now (`mate.lock`).
void lockWhereTheyAre(const AssemblyModel& model, Mate& mate);

// Where turns of a part happen and how far it reaches: the middle of its bounding box and half the
// box's diagonal (for the solver's balance of moves against turns).
struct Extent {
    solver::Vec3 middle = solver::Vec3::Zero();
    double size = 10.0;
};
Extent extentOf(const doc::PartModel& part);

} // namespace bl::assembly
