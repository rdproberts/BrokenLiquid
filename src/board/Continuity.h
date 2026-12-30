#pragma once

// Which copper of a net touches, and the shortest lines that would join what does not: the thin lines people route by.

#include "board/Parts.h"

#include <memory>
#include <span>

namespace bl::board {

// Something on a board as the layout names it. The first four are what copper of a net can be.
struct Piece {
    enum class Kind { Pad, Track, Via, Area, Print, Room, Drawing, KeepOut, Edge, Hole }; // Room: what a part takes; Hole: of the board
    Kind kind = Kind::Pad;
    QUuid id;      // of the placement, track, via, area, drawing, keep-out or hole; the edge has none
    int index = 0; // of the pad or the print in its footprint; of the piece an area is in

    auto operator<=>(const Piece&) const = default;
};

struct OpenLine {
    QUuid net;
    Point from, to; // the same when copper on two layers only lacks a via
    Piece one, other;

    bool operator==(const OpenLine&) const = default;
};

// Two pieces touch when they have a layer in common and no gap between them; vias and plated holes join all layers. What
// is still open is told by the pads: copper that leads nowhere asks for no line, but one may use it on its way. Lines go
// between the middles of pads and vias, the ends of tracks and the corners of areas. Among all sets of lines that close a
// net this is the shortest; of equally long ones it is always the same.
class Continuity {
public:
    Continuity();
    ~Continuity();
    Continuity(Continuity&&) noexcept;
    Continuity& operator=(Continuity&&) noexcept;

    // Takes over how the design is now, and looks again only at what differs from the last time. Returns the nets whose copper
    // is different.
    std::vector<QUuid> follow(const Design& now);
    // The copper an area has been filled with. Until then, and after the area is gone, it joins nothing.
    void setCopper(const QUuid& area, const planar::Area& copper);

    std::vector<OpenLine> open() const; // net by net, always in the same order
    std::span<const OpenLine> open(const QUuid& net) const;
    // Everything that hangs together with it, itself included, in order; nothing when it belongs to no net.
    std::vector<Piece> joined(const Piece& piece) const;

private:
    struct Copper;
    struct NetState;
    struct State;
    std::unique_ptr<State> m;
};

} // namespace bl::board
