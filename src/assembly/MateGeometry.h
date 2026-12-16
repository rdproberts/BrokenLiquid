#pragma once

// From what a mate references (a face, an edge, a standard plane) to the simple geometry the mate
// solver works on, in the component's own part coordinates.

#include "assembly/AssemblyModel.h"
#include "assembly/MateSolver.h"

#include <TopoDS_Shape.hxx>

#include <QString>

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

// A side of a mate as it was found in a part.
struct ResolvedRef {
    MateRef ref;
    std::shared_ptr<const doc::PartModel> part;
    MateGeometry geometry;
};
// mateGeometry() of side `side` of the mate, kept in the mate until that side or `part` is another.
const MateGeometry& resolvedGeometry(Mate& mate, size_t side, const std::shared_ptr<const doc::PartModel>& part);

// A reference to a face or edge of the component's part (`sub` in part coordinates, as the part's
// bodies have it); nullopt for anything else.
std::optional<MateRef> referenceTo(const Component& component, const TopoDS_Shape& sub);
// The face or edge `ref` stands for, in part coordinates; null for planes, origins and lost references.
TopoDS_Shape referencedShape(const MateRef& ref, const doc::PartModel* part);

// The mate types that join these two kinds of geometry, the one most likely meant first.
std::vector<MateType> matesFor(solver::Primitive::Kind first, solver::Primitive::Kind second);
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
