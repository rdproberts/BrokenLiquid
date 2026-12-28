#pragma once

// Connection points and clips of a part (docs/adr/0019-connection-points.md): the feature's pins worked out, and the
// choices a pick leaves open.

#include "doc/PartModel.h"

#include <array>
#include <string_view>

namespace bl::doc {

inline constexpr std::array<std::string_view, 3> pinOrderNames{"rows", "zigzag", "around"}; // in files and scripts
inline constexpr int kMostPins = 10'000; // in one feature

// What a connection point feature makes in `state`, without its id. Null, with `why`, if a reference is gone, the
// directions are parallel or the two picks do not span the rows.
std::optional<BuiltConnection> connectionOf(const ConnectionParams& params, const BuildState& state, QString* why = nullptr);

int pinCount(const ConnectionParams& params); // 0 for a clip
struct PinPlace {
    int row = 0, column = 0;
};
PinPlace pinPlace(PinOrder order, int index, int perRow, int rows); // of the pin counted as `index`, from 0
QString numberedTwice(const BuiltConnection& built);                // the first number that two pins have, or empty

// Whether what is picked has its name from a file that was read, so that the name says nothing about another version
// of that file.
bool namedByFile(const PartModel& model, const PointRef& ref);
bool namedByFile(const PartModel& model, const AxisRef& ref);

// The way a wire leaves from the picked place: out of a flat face or the flat face round an edge, otherwise along the
// axis of a round one, away from the middle of the body. Null if the pick has no such direction.
std::optional<Heading> outOf(const PointRef& at, const BuildState& state);
// Turns a reference into numbers, as it is in `state`. False if it cannot be found.
bool fix(PointParams& place, const BuildState& state);
bool fix(Heading& heading, const BuildState& state);
// The direction up that suits the picks best, along X, Y or Z: a single row lies across it, in a grid the pins are
// as far apart along the rows as between them. One pin: Y, or -Z where wires leave along Y.
Heading upFor(const ConnectionParams& params, const BuildState& state);

} // namespace bl::doc
