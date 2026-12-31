#pragma once

// What the layout holds on to when the circuit changes. Each part on the board and each net of its copper is there as the layout
// last took it over from the circuit; what the circuit says today is something else until somebody agrees (LayoutUpdate.h).
// Everyone who shows, names or checks things on the board asks here, and not the circuit.

#include "board/Design.h"

#include <QHash>

namespace bl::board {

// --- as the board has it ---------------------------------------------------------------------------------

TakenPart takenOf(const Design& design, const Placement& placement); // without pads when it has nothing of its own yet
QString referenceOf(const Design& design, const Placement& placement); // "R1", as it is printed; empty: nothing knows it
QString netName(const Design& design, const QUuid& net);               // likewise; for many, netNames() is quicker
QHash<QUuid, QString> netNames(const Design& design);
QList<NamedNet> netsOnBoard(const Design& design); // like netsByName(), with those that only the copper still has
// The class of a net the circuit calls something else now, or has no more.
QString classFor(const NetClasses& classes, const TakenNet& net);

// --- part of settle() ------------------------------------------------------------------------------------

// After the nets have been worked out again: `before` and `classes` are those of the last time. The layout keeps the names of the
// nets it has copper or pads on. A net that has all its pins again under another id is still that net, and gets the new id.
void holdOn(Design& design, const QList<Net>& before, const NetClasses& classes);
// What has been placed since is as the circuit says.
void takeNew(Design& design);
// Forgets the nets that nothing on the board is on, or that the circuit calls the same again, and copper that has been deleted.
void tidyNets(Design& design);

// The layout as if it had been made just now from this circuit. For designs that are made in one go.
void takeAll(Design& design);
// For files: without what the circuit says as well. A layout in step with its circuit is saved as it always was.
Layout withoutWhatAgrees(const Design& design);

} // namespace bl::board
