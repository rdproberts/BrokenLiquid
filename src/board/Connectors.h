#pragma once

// Which parts of a board design are its connectors, and what is on their pins, as the circuit has it. What they look like and where
// their pins are is worked out with the board in 3D (doc/BoardConnectors.h).

#include "board/Design.h"
#include "doc/BoardConnectors.h"

namespace bl::board {

// Whether its component in the library says that it is a plug, a socket or a terminal.
bool isPlug(const Design& design, const Component& component);
// What its pins are called in the symbol, by the number of the pad.
QHash<QString, QString> padNames(const Design& design, const Component& component);

// The pins of all connectors, those that are not placed yet included. Nets the circuit gives no name have no signal: the numbers
// they get change with every edit.
std::vector<doc::BoardPin> connectorPins(const Design& design);
std::vector<doc::BoardPin> connectorPins(const QString& path, QString& error); // of a board design file

} // namespace bl::board
