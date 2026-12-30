#pragma once

#include "doc/PartModel.h"

namespace bl::route {
struct Path;
}

namespace bl::doc {

struct RouteNode {
    enum class Kind { Free, Pin, Clip, Junction, Splice };
    QUuid id = QUuid::createUuid();
    Kind kind = Kind::Free;
    QUuid connection, link; // link to another occurrence, empty for this part
    QString pin;
    gp_Pnt at; // last known in part coordinates for a linked connection
    std::optional<gp_Dir> direction;
    double straight = 0;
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
};

struct RouteSegment {
    QUuid id = QUuid::createUuid();
    std::vector<QUuid> nodes, wires;
    bool smooth = true;
    double radius = 0;
};

struct RouteGraph {
    std::vector<RouteNode> nodes;
    std::vector<RouteSegment> segments;
    std::vector<RouteWire> wires;
    bool individual = false;
};

struct BuiltRoute {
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
void buildRoute(Feature& feature, BuildState& state);

} // namespace bl::doc
