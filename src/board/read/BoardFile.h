#pragma once

#include "board/read/Expression.h"
#include "planar/Point.h"

#include <array>
#include <filesystem>
#include <map>
#include <optional>

namespace bl::board::read {

using planar::Point;
using Length = std::int64_t;

// Coordinates follow the source axes. Footprint children are local, board
// geometry is absolute. Lengths are nm, angles are degrees. Keep layer
// names and masks literally, including wildcards and non-copper layers.
// The angle of a pad or a text already contains the angle of the part it belongs to;
// its position is still along the axes of the part.
struct Placement {
    Point at;
    double angle = 0;
};

struct Curve {
    Point start, end;
    std::optional<Point> mid; // point on a circular arc
    std::string id;
    Location where;
};

struct Loop {
    std::vector<Curve> edges;
    bool cutout = false; // odd nesting depth, independent of winding
};

struct LayerEntry {
    std::string id, name, type, alias;
};

struct Net {
    std::string id, name;
};

struct NetClass {
    std::string name, description;
    std::map<std::string, Length> sizes;
    std::vector<std::string> members;
};

struct Drill {
    Point size;
    bool oval = false;
};

struct Pad {
    std::string id, number, type, shape, pinFunction, pinType;
    Placement place;
    Point size, rectDelta;
    Point offset; // of the copper's middle from `place`, which is where the hole is
    double roundRatio = 0, chamferRatio = 0;
    std::optional<Drill> hole;
    std::vector<std::string> layers, chamfer;
    Net net;
    std::string anchor; // the shape under a custom pad, "circle" or "rect"
    std::vector<Expression> primitives; // local geometry of custom pads
};

struct Model {
    std::string name;
    std::array<Length, 3> offset{};
    std::array<double, 3> scale{1, 1, 1}, rotation{};
};

struct Text {
    std::string id, role, value, layer;
    Placement place;
    Point size;
    Length width = 0;
    bool hidden = false;
};

struct Polygon {
    std::string layer;
    std::vector<Curve> edges;
};

struct FillSegment {
    std::string layer;
    Curve path;
};

struct Zone {
    std::string id, name;
    Net net;
    std::vector<std::string> layers;
    std::vector<Polygon> outlines, filled;
    std::vector<FillSegment> fillSegments;
    bool fillRequested = false, keepout = false;
    std::vector<std::string> forbidden; // what a keep-out keeps out, in the file's words
};

struct Part {
    std::string id, library, reference, value, layer;
    Placement place;
    bool bottom = false;
    std::vector<Pad> pads;
    std::vector<Model> models;
    std::vector<Text> texts;
    std::vector<Zone> zones;
};

struct MountingHole {
    size_t part, pad; // indices into the source, including plated mounting pads
};

struct Track {
    Curve path;
    std::string layer;
    Length width = 0;
    Net net;
};

struct Via {
    std::string id, type;
    Point at;
    Length size = 0, drill = 0;
    std::vector<std::string> layers;
    Net net;
};

struct BoardFile {
    std::string version;
    std::optional<Length> thickness;
    std::vector<LayerEntry> layers;
    std::vector<Loop> outline;
    std::vector<Part> parts;
    std::vector<Track> tracks;
    std::vector<Via> vias;
    std::vector<Zone> zones;
    std::vector<Text> texts;
    std::vector<Net> nets;
    std::vector<NetClass> classes;
    std::vector<MountingHole> mountingHoles;
    // What was left out, by the file's words for it. Settings and notes that change neither
    // a shape, a place nor a connection are not worth a word to anyone and not counted.
    std::map<std::string, size_t> skipped;
    size_t skippedCount() const;
};

Part readFootprint(const Expression& root);
Curve readCurve(const Expression& item);
// The default allows a micrometre of rounding between independently drawn ends.
// It is a reading tolerance only. An open contour raises Error at its loose end.
BoardFile readBoard(std::string_view input, Length tolerance = 1000);
BoardFile openBoard(const std::filesystem::path& file, Length tolerance = 1000);

} // namespace bl::board::read
