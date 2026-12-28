#pragma once

#include "planar/Area.h"

#include <optional>
#include <string>
#include <variant>

namespace bl::fabrication::gerber {

using planar::Length;
using planar::Point;
enum class Part { Single, Array, FabricationPanel, Coupon };
enum class LayerKind { Copper, Mask, Legend, Paste, Profile };
enum class Side { Top, Inner, Bottom };
enum class Use { None, ComponentPad, SmdPad, MaskDefinedPad, ViaPad, Conductor, Profile, NonConductor,
                 Automatic };

struct File {
    LayerKind kind = LayerKind::Copper;
    Side side = Side::Top;
    int number = 1; // copper layers are numbered from the top
    bool negative = false;
    bool plated = false; // profile
};

struct Attributes {
    Use use = Use::None;
    std::optional<std::string> net; // empty string means deliberately disconnected
    std::string component;
    std::optional<std::string> pin;
    std::string pinFunction;
    bool clear = false;
};

struct Circle { Length diameter; };
struct Rectangle { Point size; };
struct Obround { Point size; };
struct Rounded { Point size; Length radius; };
struct Polygon { planar::Ring vertices; }; // relative to the flash origin

struct Flash {
    std::variant<Circle, Rectangle, Obround, Rounded, Polygon> shape;
    Point at;
    double angle = 0; // anticlockwise degrees
    Attributes attributes;
};

struct Stroke {
    Point start, end;
    Length width;
    std::optional<Point> centre; // equal ends with a centre give a full circle
    bool clockwise = false;
    Attributes attributes{Use::Automatic};
};

// A hole in a region erases what lies in it, also what other objects drew there before: put the
// regions of a layer in front of the pads and tracks that stand in their openings.
struct Region {
    planar::Area area;
    Attributes attributes{Use::Automatic};
};

// All files in a fabrication set use the same coordinates, at scale 1:1,
// seen from the top. The writer declares this alignment in the file header.
struct Layer {
    File file;
    Part part = Part::Single;
    std::string creationDate; // ISO date and time, omitted when empty
    std::vector<std::variant<Flash, Stroke, Region>> objects;
};

struct Material {
    std::string type; // stack order from the top, including dielectric and coatings
    std::optional<Length> thickness;
    std::string material;
};

struct JobFile {
    std::string path;
    File file;
};

struct Job {
    Point size;
    Length thickness;
    std::string finish;
    std::vector<Material> stack;
    std::vector<JobFile> files;
    std::string creationDate;
};

// UTF-8 file contents with LF line ends. Invalid input raises std::invalid_argument.
std::string write(const Layer& layer);
std::string writeJob(const Job& job);

} // namespace bl::fabrication::gerber
