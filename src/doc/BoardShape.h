#pragma once

#include "doc/BoardWay.h"
#include "kernel/Naming.h"
#include "planar/Point.h"

#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>
#include <QColor>
#include <QUuid>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bl::doc {

struct BuiltConnection;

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
        bool operator==(const Hole&) const = default;
    };
    struct Pin {
        std::string number, signal;
        Point at; // local to the placement
        std::string name; // "SDA", as its symbol or the file calls it
        bool operator==(const Pin&) const = default;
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
        bool operator==(const Placement&) const = default;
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
    std::map<std::string, BoardWay> connectors; // what somebody has put right, by the identity of the part. A reload keeps it
    // A STEP plate retains the supplied solid, including rebates and any fused parts.
    // Its face roles are in traversal order. Hole indices take their names after matching.
    std::vector<std::string> plateFaces;
    bool showAreas = true;

    // What the live board of a design has besides (board/SolidBoard.h). It is worked out from the design each time and never
    // written to a part file.
    struct Body { // a solid that placements with its name share, in local millimetres
        kernel::NamedShape shape; // the names follow the part's: "/Body/Top", or "" for the part itself
        std::optional<QColor> color;
        std::vector<std::pair<std::string, QColor>> faces; // those that differ, by these names
        std::shared_ptr<const std::vector<BuiltConnection>> connections; // in the same frame as the solid
    };
    std::map<std::string, std::shared_ptr<const Body>> bodies;
    struct Finish { // colours of the plate
        QColor top, bottom, edge, plated;
        bool operator==(const Finish&) const = default;
    };
    std::optional<Finish> finish;
    struct Item { // of the parts list: what is bought for the board, alike parts together
        std::string number, description, value, kind, maker;
        std::vector<std::string> references;
        bool operator==(const Item&) const = default;
    };
    std::vector<Item> items;
    std::vector<std::string> notes; // worth knowing, and nothing wrong
    std::string remark;             // what somebody should look at: the feature gets a warning
    bool withoutPlate = false;      // there is none yet, and the parts are shown alone
};

struct Feature;
struct BuildState;
QUuid boardPartId(const QUuid& feature, const std::string& reference);
// From the frame of a part's footprint to that of the board. `thickness` in mm.
gp_Trsf boardPose(const BoardShape::Placement& part, double thickness);
// `before`: the same feature as it was built last. The plate and the parts that did not change are taken over from it.
void buildBoard(Feature& feature, BuildState& state, const Feature* before = nullptr);
TopoDS_Shape boardPrism(const BoardShape::Loop& boundary, int64_t height);

} // namespace bl::doc
