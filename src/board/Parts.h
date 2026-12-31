#pragma once

// What the circuit's components are on the board: where their pads are and on which net, what is printed round them, and
// which are not placed yet. Everyone who draws, checks or writes pads asks here. A part is as the board last took it over from the
// circuit (Taken.h).

#include "board/Design.h"

#include <vector>

namespace bl::board {

struct PlacedPad {
    Pad pad;  // on the board
    QUuid net; // null: joined to nothing
    int index = 0; // in the footprint
};

// Looks things up in a design as it was when this was made.
class Parts {
public:
    Parts() = default;
    explicit Parts(Design design);
    void follow(Design now); // the same as a new one, and quicker when the circuit is as it was

    const Design& design() const { return m_design; }
    const Component* component(const QUuid& id) const { return m_components.value(id); } // null: the circuit has it no more
    TakenPart now(const Path& path, const Component& component) const; // what the circuit says of it today
    const Footprint* footprint(const Placement& placement) const; // null: none is chosen, or the design has no copy of it
    QUuid net(const PinRef& pin) const { return m_nets.value(pin); }

    std::vector<PlacedPad> pads(const Placement& placement) const;
    std::vector<Print> prints(const Placement& placement) const; // with what stands for {reference} and {value}
    QList<Point> courtyard(const Placement& placement) const;
    planar::Bounds room(const Placement& placement) const; // a box round all of that

    std::vector<PartUse> waiting() const; // real parts that are not on the board yet, in the order they are drawn

private:
    Design m_design; // shares its lists, so that what is found below stays in place
    QHash<QUuid, const Component*> m_components;
    QHash<PinRef, QUuid> m_nets;
};

// What is new, gone or different on the board. Of a design that has not been settled a placement also when the circuit says
// something else of its footprint, its texts or the nets of its pads.
struct LayoutChange {
    bool stack = false;
    bool form = false; // the edge, the cut-outs or the holes
    std::vector<QUuid> placements, tracks, vias, areas, drawings, keepOuts;

    bool isEmpty() const {
        return !stack && !form && placements.empty() && tracks.empty() && vias.empty() && areas.empty() && drawings.empty() && keepOuts.empty();
    }
};
// Quick when one design was made from the other, however long the board's lists are.
LayoutChange changesBetween(const Design& before, const Design& now);

} // namespace bl::board
