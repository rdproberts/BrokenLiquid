#pragma once

// The paths of slot and cam mates (PLAN.md 12.1): a straight slot found from one of its faces, and
// a cam's outline found from one of the faces round it. In the part's own coordinates.

#include "assembly/MateSolver.h"

#include <QString>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <optional>

namespace bl::assembly {

// The straight slot with round ends that `face` (one of its round ends or flat sides) belongs to,
// in `solid`: Kind::Slot, with the centre of one end (`point`), its depth direction, half its width
// (`radius`) and the centre of its other end (`end`). Nullopt, with why, when it is not one.
std::optional<solver::Primitive> slotOf(const TopoDS_Shape& solid, const TopoDS_Face& face,
                                        QString* why = nullptr);

// The outline of the cam `face` belongs to: the faces round it that run along one direction (flat,
// round or drawn out along it), cut across that direction through the middle of `face`. Kind::Cam,
// with that direction and the outline (`profile`). Nullopt, with why, when the face is not one.
std::optional<solver::Primitive> camOf(const TopoDS_Shape& solid, const TopoDS_Face& face,
                                       QString* why = nullptr);

} // namespace bl::assembly
