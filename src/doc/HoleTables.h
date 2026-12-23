#pragma once

// Standard hole sizes (PLAN.md 6.7, Hole): clearance holes with the recesses for socket head and
// countersunk screws, and tapped holes, in ISO metric and ANSI inch. All values are in mm.

#include "doc/PartModel.h"
#include "doc/ThreadTables.h"

#include <QString>

#include <optional>
#include <span>

namespace bl::doc {

// A clearance hole (normal fit) for a screw, the counterbore for its socket head and the countersink
// for its flat head.
struct ClearanceSize {
    const char* name; // "M6", "1/4"
    double clearance, counterbore, counterboreDepth, countersink;
};

// A thread and the drill for tapping it.
using ThreadSize = ThreadSpec;

std::span<const ClearanceSize> clearanceSizes(HoleStandard standard);
// Metric: coarse, fine, then pipe threads ("G1/4"). Inch: UNC, then UNF.
std::span<const ThreadSize> threadSizes(HoleStandard standard);
// "M6" and "1/4", as in the table, or with a thread's pitch ("M6x1").
const ClearanceSize* findClearance(HoleStandard standard, const QString& name);
const ThreadSize* findThread(HoleStandard standard, const QString& name);
// The screw thread (no pipe thread) whose major diameter is nearest: the coarse one of its size.
const ThreadSize* nearestThread(HoleStandard standard, double major);
// The usual angle across a countersink: 90 degrees for metric screws, 82 for inch ones.
double standardCountersinkAngle(HoleStandard standard);

// The callout a drawing puts on `count` holes of one hole feature, in the units of its standard:
// "4× Ø6.6 THRU, ⌴ Ø11 ↧ 6.4", "Ø5 ↧ 15, M6x1 ↧ 12".
QString holeCallout(const HoleParams& params, int count = 1, std::optional<HoleStandard> units = {});
// "M16x2 × 30 LONG": what a Thread feature cuts.
QString threadCallout(const ThreadParams& params, HoleStandard units);

} // namespace bl::doc
