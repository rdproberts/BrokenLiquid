#pragma once

// From what a mate references (a face, an edge, a standard plane) to the simple geometry the mate
// solver works on, in the component's own part coordinates.

#include "assembly/AssemblyModel.h"
#include "assembly/MateSolver.h"

#include <QString>

#include <optional>

namespace bl::assembly {

struct MateGeometry {
    std::optional<solver::Primitive> primitive; // nullopt: the reference is gone or cannot be mated
    kernel::RefStatus status = kernel::RefStatus::Exact;
    QString why; // when there is no primitive, or the reference had to be repaired
};

// `part` is the component's built part; null for the assembly's own planes and origin.
MateGeometry mateGeometry(const MateRef& ref, const doc::PartModel* part);

// Where turns of a part happen and how far it reaches: the middle of its bounding box and half the
// box's diagonal (for the solver's balance of moves against turns).
struct Extent {
    solver::Vec3 middle = solver::Vec3::Zero();
    double size = 10.0;
};
Extent extentOf(const doc::PartModel& part);

} // namespace bl::assembly
