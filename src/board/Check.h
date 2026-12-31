#pragma once

// Whether something may lie at a place of a board, and if not, what is in the way. Drawing by hand, moving parts and the
// check of the whole board all ask here, so they cannot disagree.

#include "board/Continuity.h"
#include "planar/Neighbours.h"

#include <QSet>

#include <memory>

namespace bl::board {

struct Breach {
    Piece what;                 // of the thing asked about
    std::optional<Piece> other; // what is in its way; without one, a size of its own is wrong
    std::optional<Rule> rule;   // without one: it lies in a keep-out, or two parts stand on one place
    Scope from;                 // where the limit was given
    Layer layer;                // where it is the strictest
    Length limit = 0;           // at least; at most for TrackMax and HoleMax
    planar::Distance found;     // how near it is, and from where to where; for a size, how large it is
};

// How the rules of Rules.h are taken:
//   Copper keeps the clearance from all copper that is not of its net. Copper without a net keeps it from everything.
//   Between pads, and between a pad and a track, there may be a rule of its own; the stricter one holds. Between the pads of
//   one part, whose pitch its maker has chosen, the board's pad clearance is enough, but not what a class of nets asks for.
//   A hole keeps its clearance from the copper of other nets, and an unplated one from that of all.
//   Vias are covered with solder mask, pads are open as far as they say.
//   Filled areas give way: they are never in the way of anything else, but may be too near to it themselves.
// Exactly the limit is allowed. An area that is forbidden, and the room of another part, may be touched and not entered.
class Check {
public:
    using Ids = QSet<QUuid>;

    Check();
    ~Check();
    Check(Check&&) noexcept;
    Check& operator=(Check&&) noexcept;

    void follow(const Design& now); // looks again only at what differs from the last time
    // The board without its cut-outs, for a design that has no outline of its own: that of the design counts for more. Without
    // either nothing is outside or too near to the edge.
    void setBoard(planar::Area inside);
    void setCopper(const QUuid& area, planar::Area copper); // what an area has been filled with; empty: nothing

    // Everything that is wrong with it there, the worst first. What has the same id is never in its way, nor is `without`:
    // what is moved along. The design does not have to know it.
    std::vector<Breach> of(const Track& track, const Ids& without = {}) const;
    std::vector<Breach> of(const Via& via, const Ids& without = {}) const;
    std::vector<Breach> of(const Placement& part, const Ids& without = {}) const; // its pads, print and the room it takes
    std::vector<Breach> of(const Drawing& drawing, const Ids& without = {}) const;
    std::vector<Breach> of(const BoardHole& hole, const Ids& without = {}) const; // one of the outline
    std::vector<Breach> of(const CopperArea& area, const planar::Area& copper, const Ids& without = {}) const;
    // The same for something of the design where it is, with what is wrong inside a part.
    std::vector<Breach> at(const QUuid& id) const;

    // How far a straight track gets on its way from one end to the other: the last place where nothing is wrong, and what
    // stops it there. When it cannot even begin that is where it begins. Its width is not looked at.
    struct Stop {
        Point at;
        std::optional<Breach> by;
    };
    Stop reach(const Track& track, const Ids& without = {}) const;

    // The pads, tracks and vias whose copper touches that of a track, a via or the pads of a part, or a disc on a layer; whatever
    // their nets are.
    std::vector<Piece> touching(const QUuid& id) const;
    std::vector<Piece> touching(Point at, Length size, Layer layer) const;

    // What the copper of an area is filled round: all that is on its layer or goes through it, and is no further from `box`
    // than anything has to be.
    struct Near {
        Piece piece;
        const planar::Shape* shape = nullptr; // until the next follow()
        bool isHole = false;                  // the hole itself, not the copper round it
        bool isOwn = false;                   // copper of its net: it may touch that
        bool isDrilled = false;               // a pad with a hole
        double angle = 0.0;                   // of a pad
        Length distance = 0;                  // to keep from it; from its own, if it were another's
    };
    std::vector<Near> round(const CopperArea& area, const planar::Bounds& box) const;
    Length distance(const CopperArea& one, const CopperArea& other) const; // that their copper keeps; 0: it is one net's

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace bl::board
