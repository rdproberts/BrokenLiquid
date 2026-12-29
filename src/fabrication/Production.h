#pragma once

#include "planar/Area.h"

#include <optional>
#include <string>

namespace bl::fabrication {

using planar::Length;
using planar::Point;

// Through holes in board coordinates. For a slot give the centres of the two round ends.
struct DrillHit {
    Length diameter;
    bool plated;
    Point start;
    std::optional<Point> end;
};

struct DrillFiles {
    std::string plated, unplated; // empty where the board has no such holes
};

DrillFiles writeDrills(std::span<const DrillHit> holes, int copperLayers);

// Angles follow the board model. On the bottom the footprint is mirrored left to right
// before turning anticlockwise as seen from the top.
struct Placement {
    std::string reference, value, package;
    Point at;
    double angle;
    bool bottom;
};

enum class Field { Reference, Value, Package, X, Y, Angle, Side };
struct Column {
    Field field;
    std::string heading;
};

enum class BottomAngle { FromTop, FaceOn };
struct PlacementTable {
    std::vector<Column> columns;
    Point origin;
    BottomAngle bottom = BottomAngle::FromTop;
    std::string topName = "Top", bottomName = "Bottom";
};

PlacementTable referenceValuePackage();
PlacementTable designatorMidLayer();
std::string writePlacements(std::span<const Placement> parts, const PlacementTable& format);

enum class Access { Both, Top, Bottom };

struct TestPoint {
    std::string net; // empty for an isolated pad
    std::string reference, pin; // empty for a via
    Point at;
    Point size; // diameter in x and zero in y for a round pad
    Length hole = 0;
    Access access = Access::Both;
    double angle = 0;
    bool via = false;
    bool plated = true;
    bool topMask = false, bottomMask = false; // covered by solder mask there
};

// IPC-D-356A through vias and pads, in whole micrometres. A net name that does not fit (over 14 characters, spaces,
// other alphabets) gets an alias of its own. A reference over 6 or a pin over 4 characters raises std::invalid_argument.
std::string writeTestNetlist(std::span<const TestPoint> points, int copperLayers);

} // namespace bl::fabrication
