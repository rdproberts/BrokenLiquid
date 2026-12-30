#pragma once

#include "electrical/Page.h"

#include <QSet>
#include <map>
#include <optional>
#include <set>

namespace bl::electrical {

struct WireBox {
    Point low, high;
};
// What a path goes round. It may cross the lines, and never meets or follows one.
struct WireSpace {
    std::vector<WireBox> boxes;
    std::set<Point> pins; // and everything else that joins a wire passing over it
    std::vector<Line> lines;
    std::set<Point> names; // of the pins: where only a name stands
};

// Try both corners before searching for a short way round symbol bodies.
std::vector<Point> wirePath(Point a, Point b, const WireSpace& space, bool verticalFirst = false);
// Adds the wires that a path between these two places must not join on its way: all but those that are there already.
void avoidOthers(WireSpace& space, const Page& page, const PinsOf& pins, Point a, Point b);
bool onWire(const Line& line, Point at);
std::optional<Point> wireSnap(const Page& page, const WireSpace& space, Point at, double reach);
void addWire(Page& page, const std::vector<Point>& points);
bool splitWireAt(Page& page, QUuid id, Point at);
// The point of the grid nearest to the middle where nothing else meets the wire.
std::optional<Point> middleOfWire(const Page& page, QUuid id);
bool joinWires(Page& page, const QSet<QUuid>& ids);
std::map<Point, QUuid> wireDots(const Page& page, const WireSpace& space);

struct Stretched {
    QString problem; // why the move is refused, and the page is to be put back
    bool joins = false; // something open gets a connection, or the end of a wire was dragged to another net
};
// The page already has the moved symbols. Recover the attached wires
// from their previous meeting places, then check the connections.
// Wires keep their corners as long as there is room for them, and labels go along with them.
// `pulled`: ends of wires that go elsewhere as well.
Stretched stretchWires(Page& page, const Page& before, const PinsOf& pins, const WireSpace& space,
                       const QSet<QUuid>& ids, const Pose& by, std::optional<Point> grip = {},
                       const std::map<Point, Point>& pulled = {});
} // namespace bl::electrical
