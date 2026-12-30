#pragma once

// The copper that copper areas are filled with. The boundary somebody drew is the one thing that is kept of an area; its copper
// is worked out from that and from all that lies round it, so it carries what it was worked out from. When that is something
// else today, the copper is out of date.
//
// How areas are filled:
//   Up to their boundary and the edge of the board, from whose edge they stay away as the rules say.
//   Round all copper and holes of other nets, as far as the rules or their own distance ask for, whichever is more, and round
//   keep-outs for areas. Nothing narrower than their smallest width is left.
//   Pads and vias of their own net are joined by spokes, all round or not at all, each kind as the area says. A pad asked for
//   spokes that has fewer of them than the area asks for is told.
//   Where two areas of different nets meet on a layer, the lower one keeps away from the boundary of the higher one, whatever
//   the higher one could fill of it. So no area waits for another, and a change of one leaves the others as they are, unless
//   it is a boundary. Higher is the larger order; of equal ones the smaller area, so that one drawn into another is seen.
//   An area without a net has nothing to be loose from: it keeps all its islands.

#include "board/Continuity.h"

#include <nlohmann/json_fwd.hpp>

#include <atomic>
#include <memory>

namespace bl::board {

struct WeakPad {
    Piece pad;
    Point at;       // its middle
    int spokes = 0; // that are left

    bool operator==(const WeakPad&) const = default;
};

struct Filling {
    QUuid net;
    Layer layer;
    planar::Area copper;
    QByteArray from; // a number for all it was worked out from; empty: it could not be filled
    std::vector<WeakPad> weak;
};
// Whether a filling can stand for the area until there is a newer one: on another layer or for another net it cannot.
bool fits(const Filling& filling, const CopperArea& area);

// Inside the edge of the board, without its cut-outs; the holes are not taken out. Empty when the edge is not closed.
planar::Area boardOf(const Design& design);
// Where the copper of an area may be: on the board, inside its boundary, and not in what is cut out of it.
planar::Area boundaryOf(const CopperArea& area, const planar::Area& board);

// In files: only what the copper is, and what from. Whatever cannot be read is left out, as it can be worked out again.
nlohmann::json toJson(const Fillings& fillings, const Layout& layout);
Fillings fillingsFrom(const nlohmann::json& j, const Layout& layout);

// Fills the areas of a design, and again only where something is different. It works on a copy of the design it is given, so it
// may run in a thread of its own; one thing at a time.
class Filler {
public:
    Filler();
    ~Filler();
    Filler(Filler&&) noexcept;
    Filler& operator=(Filler&&) noexcept;

    // Another thread may ask each of these to stop. Then the answer is no, and the next call goes on from there.
    using Stop = const std::atomic_bool*;

    bool follow(const Design& now, Stop stop = nullptr); // finds out what the areas would be filled from now
    // Whether the filling the design came with is what one would get now.
    bool isCurrent(const QUuid& area) const;
    // Fills those of which it is not. Areas on layers the board does not have get no copper.
    bool fill(Fillings& fresh, Stop stop = nullptr, unsigned threads = 0); // 0: as many as there are

private:
    struct State;
    std::unique_ptr<State> m;
};

// At once: the design with all its areas filled as they have to be.
void fillAll(Design& design);

} // namespace bl::board
