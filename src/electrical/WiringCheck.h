#pragma once

// The check of a wiring project: what the wires join that should not be joined, what is open, and what does not fit. Pins are judged
// by their kind, and by the names of their signals where no kind is given. It can tell what looks wrong, and never that
// something is safe.

#include "electrical/WiringFit.h"
#include "electrical/WiringRules.h"

namespace bl::electrical {

class WiringDocument;

struct WiringFinding {
    WiringFault fault = WiringFault::WireOpen;
    FindingWeight weight = FindingWeight::Error;
    QString text, help; // what is wrong in one sentence, and what to do
    QList<QUuid> wires, pins; // it is about
    QUuid item;   // the device, splice, cable or harness, if it is about one
    QString key;  // the same for the same thing, whatever else changes: see WiringRules::ignored
    QString ignored; // why it may stay; empty: it counts
};

// In the order of WiringFault, errors first, what is ignored included.
QList<WiringFinding> wiringFindings(const WiringDocument& project, const WiringFit& fit = {});

// In words: "3 errors, 1 warning", "Nothing found". Without those that are ignored.
QString summaryOf(const QList<WiringFinding>& findings);

QString pinText(const Project& project, const QUuid& pin); // "GND (A1.J1.3)"

} // namespace bl::electrical
