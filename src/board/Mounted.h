#pragma once

// A part of a circuit board that is picked where the board is built in: in a part, in an assembly, or in an assembly inside it.

#include "board/Circuit.h"

#include <TopoDS_Shape.hxx>

#include <optional>

namespace bl::assembly {
struct AssemblyModel;
}
namespace bl::doc {
struct PartModel;
}

namespace bl::board {

// What a board calls the face that is picked, or the one that a picked edge or corner belongs to, with the names of the feature and
// of the components on the way to it before: "arm|board|…/Board/…". Empty: it is no face of a board.
std::string boardFace(const doc::PartModel& model, const TopoDS_Shape& picked);

struct MountedPart {
    QString file; // of the board's design
    PinRef part;  // without a number
};
// Nothing: what is picked belongs to no part of a board that was made here. Mounting holes are parts.
std::optional<MountedPart> mountedPart(const doc::PartModel& model, const TopoDS_Shape& picked);
// Likewise of a component, with the shape as it lies in the component.
std::optional<MountedPart> mountedPart(const assembly::AssemblyModel& model, const QUuid& component, const TopoDS_Shape& picked);

} // namespace bl::board
