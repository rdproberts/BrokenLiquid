#pragma once

#include <Eigen/Geometry>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bl::route::flat {

using Point = Eigen::Vector2d;
using Direction = Eigen::Vector3d;

struct Node {
    enum Kind { Connector, Clip, Junction, Splice, Free };
    Kind kind = Junction;
    Point size = Point::Zero(); // centred envelope in mm, including the connector table
};

struct Segment {
    std::string from, to;
    double length, diameter;
    Direction start, end; // into the segment at each node
};

struct Harness {
    std::map<std::string, Node> nodes;
    std::map<std::string, Segment> segments;
    std::vector<std::string> trunk; // node ids in order, starting at the fixed root
};

struct Bend {
    double fraction = 0.5; // distance to bend divided by segment length
    double turn = 0; // radians from the first leg
};

// Absolute angle in segment order. A cut has a separate direction from the far end.
struct Arrangement {
    double angle = 0;
    std::optional<Bend> bend;
    std::optional<double> other;
    std::optional<double> drawn; // chosen length on a compact diagram, in view coordinates
};

struct Options {
    std::map<std::string, Arrangement> saved;
    std::optional<Point> page; // printable width and height for a compact diagram, otherwise full size
    double gap = 1; // drawing clearance in mm, adjustable
};

struct Stroke {
    std::string segment;
    std::string from, to; // empty to for each half of a cut
    std::vector<Point> points;
    double length = 0; // real length represented, even in a compact diagram
};

struct Layout {
    std::map<std::string, Point> positions;
    std::vector<Stroke> lines;
    std::map<std::string, Arrangement> arrangement;
    Point low = Point::Zero(), high = Point::Zero(); // drawing extents including envelopes and stroke widths
};

// Throws std::invalid_argument for bad data and std::runtime_error if no
// clear arrangement was found. Saved branches are fixed, even on a new page.
Layout flatten(const Harness& graph, const Options& options = {});

} // namespace bl::route::flat
