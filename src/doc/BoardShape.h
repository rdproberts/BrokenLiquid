#pragma once

#include "planar/Point.h"

#include <TopoDS_Shape.hxx>
#include <QUuid>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bl::doc {

// Settings needed to repeat an import. The fallback height is an estimate in nm.
struct BoardOptions {
    bool withParts = true, bottomUp = false;
    bool vias = false; // their holes make a plate heavy, and nothing mechanical goes through them
    int64_t minimumHeight = 0, defaultHeight = 2'000'000;
    std::map<std::string, int64_t> heights;
    std::string modelFolder;
    int plate = 0; // STEP solid number, starting at one. Zero chooses by supports.
    std::string idfLibrary; // absolute path of the paired component library
};

struct BoardLink {
    std::string path, checksum;
    int64_t modified = 0;
    BoardOptions options;
    std::vector<std::string> messages;
    std::string libraryChecksum;
};

// Snapshot of the mechanical data supplied by a board reader or a design (ADR 0020).
// All lengths are whole nanometres. The plate starts at Z = 0.
struct BoardShape {
    using Point = planar::Point;
    struct Edge {
        std::string id;
        Point start, end;
        std::optional<Point> via; // a point on the arc, absent for a line
        bool operator==(const Edge&) const = default;
    };
    using Loop = std::vector<Edge>;
    struct Hole {
        std::string name;
        Point at;
        int64_t diameter = 0;
        bool plated = false;
        std::string sourceId, reference; // name stays fixed if the reference changes
        std::string owner; // the part it belongs to, by its id in the file or its reference; "via"; empty: a fixing hole
    };
    struct Pin {
        std::string number, signal;
        Point at; // local to the placement
    };
    struct Placement {
        std::string reference, value;
        Point at;
        double angle = 0; // degrees about +Z, after turning over
        bool bottom = false;
        int64_t height = 0;
        Point low, high; // corners of the local footprint box
        std::string body;
        std::vector<Pin> pins;
        std::string sourceId, kind, key;
        bool guessed = false;
        Loop profile; // IDF package outline, in local coordinates
        int64_t offset = 0; // from the plate to the base of the package
        const std::string& identity() const { return key.empty() ? reference : key; }
    };
    struct Area {
        Loop boundary;
        bool bottom = false;
        std::optional<int64_t> height; // absent for a keep-out
        enum class Kind { Parts, Copper, Holes };
        Kind kind = Kind::Parts;
        bool both = false;
        QUuid sketch; // local areas use the live sketch instead of a copied boundary
        bool operator==(const Area&) const = default;
    };

    Loop outline;
    std::vector<Loop> cutouts;
    int64_t thickness = 0;
    std::vector<Hole> holes;
    std::vector<Placement> placements;
    std::vector<Area> areas;
    std::map<std::string, TopoDS_Shape> models; // optional solids in local millimetres, by body name
    std::optional<BoardLink> link;
    // A STEP plate retains the supplied solid, including rebates and any fused parts.
    // Its face roles are in traversal order. Hole indices take their names after matching.
    std::vector<std::string> plateFaces;
    bool showAreas = true;
};

struct Feature;
struct BuildState;
QUuid boardPartId(const QUuid& feature, const std::string& reference);
void buildBoard(Feature& feature, BuildState& state);
TopoDS_Shape boardPrism(const BoardShape::Loop& boundary, int64_t height);

} // namespace bl::doc
