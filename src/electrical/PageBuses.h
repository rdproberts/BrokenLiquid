#pragma once

// Buses on a page: several signals drawn as one thick line. A bus joins what its names say, signal by signal, and nothing by
// touching: a wire that ends on it belongs to it by its own name. See BusName.h for how the names are written.

#include "electrical/PageWires.h"

namespace bl::electrical {

// Wires that end on a bus, or start there: places in page.lines of the wire and of the bus.
std::vector<std::pair<int, int>> tapsOf(const Page& page);
bool onBus(const Page& page, Point at); // whether a bus runs through this place

// Draws a bus as addWire() draws a wire.
void addBus(Page& page, const std::vector<Point>& points);
// The names that stand on the same bus as this line or label, those that stand for one signal left out.
QStringList busNamesAt(const Page& page, const QUuid& lineOrLabel);

// Where a wire enters a bus: it stops one step before it and slants in.
struct BusEntry {
    Point out, in; // the wire's end, and the place on the bus
};
// `at`: near the bus. `from`: where the wire comes from, which says on which side of the bus it stops. Never a place where another
// wire enters: the two would be joined. None when no bus is as near as that.
std::optional<BusEntry> busEntry(const Page& page, Point at, Point from, double reach);

// stretchWires() for buses and wires. A bus that is dragged takes the slanted ends of its wires along.
Stretched stretchLines(Page& page, const Page& before, const PinsOf& pins, const WireSpace& space, const QSet<QUuid>& ids, const Pose& by,
                       std::optional<Point> grip = {});

} // namespace bl::electrical
