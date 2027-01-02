#pragma once

#include "board/BoardDocument.h"

#include <functional>

namespace bl::board {

struct FitIssue {
    QUuid first, second;       // placements; a null first is the plate, a null second the housing
    QString text, reason;      // reason given for ignoring a pair
    double volume = 0;         // cubic mm
    std::optional<double> gap; // mm
};

// The parts against each other and, if one is given, the housing, which stands in board coordinates. The plate must
// not run into it either, but may lie on it: there no clearance is asked for. A check that fails or is stopped
// throws, and leaves the last report alone. `progress` is asked as in assembly/Interference.h.
QList<FitIssue> checkFit(BoardDocument& board, double clearance, const QString& housing = {},
                         const std::function<bool(int done, int total)>& progress = {});
void allowFit(BoardDocument& board, QUuid first, QUuid second, const QString& reason);
void restoreFit(BoardDocument& board, QUuid first, QUuid second);

} // namespace bl::board
