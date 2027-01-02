#pragma once

// The electrical check of a circuit: what is joined that should not be, and what is open that should not be. It looks at what was
// worked out with the nets, and again only at the nets an edit has changed.
//
// What a pin does comes from its symbol (PinKind). Three things are told from the prefix of a part, as their symbols have only
// passive pins: a connector (J, P, X, CN) can bring in a supply; a fuse, coil, diode, transistor, switch, jumper or relay lets one
// through, and so does a resistor of at most 10 ohms; a capacitor or a test point drives no input.

#include "board/Design.h"

#include <QSet>

#include <vector>

namespace bl::board {

struct CircuitFinding {
    CircuitFault fault = CircuitFault::Drawing;
    FindingWeight weight = FindingWeight::Error;
    QString text, help; // what is wrong in one sentence, and what to do
    QUuid page, item;   // where to look; null: it is drawn nowhere
    QUuid net;          // it is about, if it is about one
    QList<PinRef> pins; // likewise
    QString key;        // the same for the same thing, whatever else changes: see CircuitRules::ignored
    QString ignored;    // why it may stay; empty: it counts
};

class CircuitCheck {
public:
    CircuitCheck();
    ~CircuitCheck();
    // Brings the list up to date with a design and what came out with its nets. Errors before warnings of the same sort, in the order
    // of CircuitFault, what is ignored included.
    const QList<CircuitFinding>& follow(const Design& design, const Drawn& drawn);
    int looked() const; // at so many nets, the last time

private:
    struct State;
    std::unique_ptr<State> m;
};

// In words: "3 errors, 1 warning", "Nothing found". Without those that are ignored.
QString summaryOf(const QList<CircuitFinding>& findings);

// Keeps one out of the count, with a reason, or takes it back in with an empty one.
bool ignoreFinding(Design& design, const QString& key, const QString& reason);
// Puts "not connected" on the open pins that a finding is about. False: it is about none.
bool markOpen(Design& design, const CircuitFinding& finding);

} // namespace bl::board
