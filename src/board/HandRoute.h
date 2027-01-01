#pragma once

// Tracks and vias as somebody draws and changes them by hand. What comes out is an edit: it is looked at first, and then made
// as one step. See ELECTRICAL.md 5.9.

#include "board/Check.h"
#include "board/Lengths.h"

namespace bl::board {

class BoardDocument;

enum class PathStyle { Octilinear, Direct, Rounded }; // 45 degrees, straight there, 45 degrees with round corners

struct RouteEdit {
    std::vector<Track> tracks; // new ones, and others as they are from now on
    std::vector<Via> vias;
    QSet<QUuid> remove;
    QString problem; // why it cannot be made

    bool empty() const { return tracks.empty() && vias.empty() && remove.empty(); }
    void apply(Design& design) const; // not with a problem
};

struct RouteStroke { // as far as it gets
    std::vector<Track> tracks;
    Point end;
    std::optional<Breach> by; // what stops it, or is broken
    bool outside = false;     // it would go further out than a board can be
};
// From one place to another for the net, layer and width of `track`. Two pieces at 45 degrees, `diagonalFirst` or last. It ends
// where a rule would be broken, or with `enforce` off goes on and is marked.
RouteStroke stroke(const Check& check, Track track, PathStyle style, bool diagonalFirst, bool enforce = true);

// An arc like `track` in place of a corner. It begins and ends `trim` nanometres from it. Nothing: there is no room for one.
std::optional<Track> roundCorner(Track track, Point from, Point corner, Point to, double trim);

QString reasonOf(const Breach& breach, BoardUnit unit = BoardUnit::Millimetre); // "0.2 mm to other copper are needed."

// Gives the edit a problem when it breaks a rule that was kept before, takes a connection away or changes something locked.
// With `enforce` off broken rules are only marked. Straight tracks are cut where new ones end on them.
void checkEdit(const BoardDocument& board, RouteEdit& change, bool enforce = true);

// The same for what is different on the copper of `next`, which was made from the board's design. Returns false, and says why,
// when it has a problem.
bool checkCopper(const BoardDocument& board, Design& next, QString* why, bool enforce = true);

// A corner, an end or a via no further than `grip` from where it is taken goes to another place. Otherwise the piece is slid
// through that place, and what it is joined to keeps its direction. Round corners stay round.
RouteEdit dragCopper(const BoardDocument& board, const QUuid& id, Point from, Point to, Length grip, bool enforce = true);

// This piece as far as the next branch or pad; with `whole` all there is between pads, with its branches.
RouteEdit deleteRun(const Design& design, const QUuid& id, bool whole);
// Takes away the old way between the two ends of a new track, if it has no branches.
void replaceRun(const Design& design, RouteEdit& edit);
void joinStraight(RouteEdit& edit); // pieces that follow each other in one direction, among the new ones

// What the drawing tools share.
double lengthOf(Point way);
bool goesOn(Point from, Point through, Point to); // straight on, but for rounding to whole nanometres

} // namespace bl::board
