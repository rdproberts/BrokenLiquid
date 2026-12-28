#pragma once

#include "planar/Point.h"

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Intermediate Data Format, Mechanical Data Exchange Specification,
// version 3.0 revision 1, 31 October 1996, sections 2 to 4.
// Coordinates follow the file axes. All distances in memory are nm.
namespace bl::board::idf {

using planar::Point;
using Length = std::int64_t;
enum class Unit { Mm, Thou };
enum class Owner { Unowned, Mechanical, Electrical };
enum class Side { Top, Bottom, Both, Inner, All };
enum class Status { Placed, Unplaced, Mechanical, Electrical };
enum class Kind { Other, RouteOutline, PlaceOutline, RouteKeepout, ViaKeepout, PlaceKeepout, PlaceRegion };

struct Header {
    std::string source = "BrokenLiquid";
    std::string date = "1970/01/01.00:00:00"; // reproducible fallback when no source date was supplied
    int revision = 1;
    bool operator==(const Header&) const = default;
};

struct Vertex {
    Point point;
    double sweep = 0; // degrees from the preceding point, positive anticlockwise
    bool operator==(const Vertex&) const = default;
};

struct Loop {
    int label = 0;
    // Repeat the first point to close. A full circle has just the centre and a rim point of sweep 360.
    std::vector<Vertex> vertices;
    bool operator==(const Loop&) const = default;
};

struct Area {
    Kind kind = Kind::Other;
    Owner owner = Owner::Unowned;
    Side side = Side::Both;
    std::optional<Length> height; // absent is unrestricted, zero excludes all in a placement keep-out
    std::string name;
    std::vector<Loop> loops;
    bool operator==(const Area&) const = default;
};

struct Hole {
    Length diameter = 0;
    Point at;
    bool plated = false;
    std::string reference, kind; // user-defined hole kinds are allowed
    Owner owner = Owner::Unowned;
    bool operator==(const Hole&) const = default;
};

struct Note {
    Point at;
    Length height = 0, width = 0;
    std::string text;
    bool operator==(const Note&) const = default;
};

struct Placement {
    std::string package, part, reference;
    Point at;
    Length offset = 0;
    double angle = 0;
    Side side = Side::Top;
    Status status = Status::Placed;
    bool locked() const { return status == Status::Mechanical || status == Status::Electrical; }
    bool operator==(const Placement&) const = default;
};

struct Board {
    Header header;
    std::string name;
    Unit unit = Unit::Mm;
    Owner owner = Owner::Unowned;
    Length thickness = 0;
    std::vector<Loop> outline; // outline first, then numbered cut-outs
    std::vector<Area> areas;
    std::vector<Hole> holes;
    std::vector<Note> notes;
    std::vector<Placement> placements;
    bool operator==(const Board&) const = default;
};

struct Component {
    bool electrical = true;
    std::string package, part;
    Unit unit = Unit::Mm;
    Length height = 0;
    Loop outline;
    std::vector<std::pair<std::string, std::string>> properties;
    bool operator==(const Component&) const = default;
};

struct Library {
    Header header;
    std::vector<Component> components;
    bool operator==(const Library&) const = default;
};

struct Design {
    Board board;
    Library library;
    bool operator==(const Design&) const = default;
};

struct Files {
    std::string board, library;
    bool operator==(const Files&) const = default;
};

// Binary file contents, with LF line ends. Throws std::invalid_argument
// on invalid records. The caller chooses where to save the two files.
std::string writeBoard(const Board& board);
std::string writeLibrary(const Library& library);
Files write(const Design& design);
// Stage the two files together before replacing the originals in their common directory.
void save(const Design& design, const std::filesystem::path& board, const std::filesystem::path& library);

} // namespace bl::board::idf
