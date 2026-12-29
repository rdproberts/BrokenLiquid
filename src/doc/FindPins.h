#pragma once

#include "doc/Connection.h"

namespace bl::doc {

// A suggestion, in row order, with the centres on the actual faces.
struct PinGroup {
    struct End {
        gp_Pnt at;
        int row, column;
    };
    std::vector<End> ends;
    gp_Dir out, up;
    double pitch = 0, size = 0;
    bool round = false, hole = false, ring = false;
    int rows = 1, columns = 1;

    // Omitted indices count from zero, before the numbering order is applied.
    ConnectionParams take(const std::vector<int>& omit = {}, bool reverse = false,
                          PinOrder order = PinOrder::AlongRows) const;
};

std::vector<PinGroup> findPins(const BuildState& state);
// Match a two-pick row or grid against the measured ends. No partial matches.
bool measurePins(ConnectionParams& p, const BuildState& state);
// Whether each pin is on an end or a hole; and which are not, in words. Empty: all are.
bool onPinEnds(const ConnectionParams& p, const BuildState& state);
QString missingPins(const BuiltConnection& point, const BuildState& state);

} // namespace bl::doc
