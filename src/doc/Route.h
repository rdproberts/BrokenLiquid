#pragma once

#include "doc/PartModel.h"
#include "route/Cut.h"

#include <limits>

namespace bl::route {
struct Path;
}

namespace bl::doc {

struct RouteDefaults {
    QUuid project;
    route::CutOptions snapshot, harness;
    bool operator==(const RouteDefaults&) const = default;
};

struct RouteNode {
    enum class Kind { Free, Pin, Clip, Junction, Splice };
    QUuid id = QUuid::createUuid();
    Kind kind = Kind::Free;
    QUuid connection, link; // link to another occurrence, empty for this part
    QString pin;
    gp_Pnt at; // last known in part coordinates for a linked connection
    std::optional<gp_Dir> direction;
    double straight = 0, allowance = 0;
    QString pinName; // last known, to match a renumbered replacement
    QString spliceKind;
    double spliceLength = 0;
    std::vector<std::pair<QUuid, QUuid>> pairs; // original continuations for removing a splice
};

struct RouteWire {
    QUuid id = QUuid::createUuid();
    QString name, source; // snapshot of the library entry
    double diameter = 0, fixedBend = 0;
    std::optional<QColor> colour, stripe;
    QString colourCode; // "GNYE", for lists
    route::CutOptions cut;
    double movingBend = 0;
};

struct RouteSegment {
    QUuid id = QUuid::createUuid();
    std::vector<QUuid> nodes, wires;
    bool smooth = true;
    double radius = 0;
};

// The last table entries used by a harness. The project owns the editable
// records. This copy also gives the parts list when the part is opened alone.
struct HarnessEnd {
    QUuid device, pin;
    QString tag, partNumber, number;
    QList<QUuid> component;
    QString maker;
    bool operator==(const HarnessEnd&) const = default;
};
struct HarnessRow {
    QString number, cable, cableType;
    HarnessEnd from, to;
    bool operator==(const HarnessRow&) const = default;
};
struct HarnessSnapshot {
    QUuid project, harness;
    QString name;
    double fallbackDiameter = 0;
    QMap<QUuid, HarnessRow> rows;
    bool operator==(const HarnessSnapshot&) const = default;
};

struct PreparedPaths;
struct RouteGraph {
    std::vector<RouteNode> nodes;
    std::vector<RouteSegment> segments;
    std::vector<RouteWire> wires;
    bool individual = false;
    std::shared_ptr<const HarnessSnapshot> snapshot;
    std::shared_ptr<const PreparedPaths> prepared;
};

struct WireCut {
    route::Cut settings;
    double length = 0, cutLength = 0;
    double tightest = std::numeric_limits<double>::infinity(), required = 0; // required: by the wire's data, 0 unknown
    bool tight = false; // some bend is under that, or under the radius asked of its run
};

struct TightBend {
    QUuid segment;
    gp_Pnt at;
    double radius, required;
};

struct BuiltRoute {
    QMap<QUuid, WireCut> cuts;
    std::vector<TightBend> bends;
    QMap<QUuid, std::shared_ptr<const route::Path>> paths;
    QMap<QUuid, RouteNode> nodes;
    struct Way {
        std::vector<QUuid> segments, ends; // one more end than segments, in travel order
        double length = 0, offsetError = 0;
    };
    QMap<QUuid, Way> ways;
    QMap<QUuid, double> diameters;
    struct Finish {
        std::optional<QColor> colour;
        std::vector<std::pair<kernel::FaceRef, QColor>> stripes;
    };
    QMap<QUuid, Finish> finishes;
};

// The same lookup for a local rebuild and for a link in context.
QString locateRouteNode(RouteNode& node, const std::vector<BuiltConnection>& connections,
                        const gp_Trsf& placement = {});
void buildRoute(Feature& feature, BuildState& state, const RouteDefaults* defaults = nullptr,
                bool pathsOnly = false);
TopoDS_Shape cableShape(const RouteSegment& segment, const route::Path& path, const RouteWire& wire);

// The settings that hold for a wire, whose two ends add `start` and `end` where nothing else is said.
route::Cut cutOf(const RouteWire& wire, const RouteDefaults* defaults, double start = 0, double end = 0);
// The least radius by the wire's data, 0 unknown.
double requiredBend(const RouteWire& wire, const route::Cut& cut);

class Document;
struct WireCutEdit {
    QUuid feature, wire;
    route::CutOptions options;
};
void setRouteCuts(Document& document, const RouteDefaults& defaults, const std::vector<WireCutEdit>& wires = {});
void setWireCut(Document& document, QUuid feature, QUuid wire, const route::CutOptions& options);

} // namespace bl::doc
