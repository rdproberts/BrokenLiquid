#pragma once

// The connectors of a circuit board: which of its parts are any, which way their wires leave, and their pins with the signals
// of the board. They become connection points of the board's part (ADR 0019), so that cables find them like those of a connector
// that is a part of its own.

#include "doc/BoardShape.h"

#include <QString>

#include <optional>
#include <string_view>

namespace bl::doc {

std::optional<BoardWay> boardWay(std::string_view name); // from files

// Whether a part is a connector, by how it is called: "J3", "P1", "X2", "CN4", "CON1", or a footprint such as "PinHeader_1x04".
bool isConnector(std::string_view reference, std::string_view kind);
// Which way the wires leave it, one from Up on; null: it is none. What somebody has put right comes first. Otherwise
// a footprint that says "vertical" or "horizontal" is believed, and a body that reaches far over its pads on one side lies.
std::optional<BoardWay> wayOf(const BoardShape& board, const BoardShape::Placement& part);
// As seen from above the board, in quarter turns from +X: where a way to the side points once the part is placed, and back.
int sideOf(const BoardShape::Placement& part, BoardWay way); // from Right on
BoardWay wayTo(const BoardShape::Placement& part, int side);

// The connection points of all connectors, `feature` being the board's. One whose body has points of its own
// (BoardShape::Body::connections) has those, with the signals of the board. A connector without known pins, as from a STEP
// file, has one pin without a number.
std::vector<BuiltConnection> boardConnections(const BoardShape& board, const QUuid& feature);

// The name of the net on a pin; empty for one that nobody named.
QString signalOf(const BoardShape::Pin& pin);

// A pin of a board's connector, as wiring sees it.
struct BoardPin {
    QString key;    // stays the same while the board is worked on: its part and its number
    QString number; // "J1.3"
    QString name, signal;
    bool operator==(const BoardPin&) const = default;
};
std::vector<BoardPin> boardPins(const BoardShape& board);

} // namespace bl::doc
