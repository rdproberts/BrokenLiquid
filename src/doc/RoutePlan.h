#pragma once

#include "doc/Route.h"
#include "route/Along.h"

#include <QSet>
#include <nlohmann/json_fwd.hpp>

namespace bl::doc {
struct PathEnd {
    gp_Pnt at;
    QUuid clip;
};
struct PreparedStretch {
    QString name;
    PathEnd from, to;
    double diameter = 0;
    route::Use use = route::Use::Normal;
    QUuid sketch;
    sketch::Id line = 0;
};
struct PreparedPaths {
    std::vector<PreparedStretch> paths;
    double penalty = 3; // editable preference per mm away from a guide
    std::optional<double> reach;
    QMap<QUuid, route::Use> rules;
    struct Step {
        QString name;
        double from, to;
    };
    QMap<QUuid, QList<Step>> courses; // without a step: straight from pin to pin, the paths being the longer way
};
struct Routing {
    RouteGraph graph;
    std::shared_ptr<const BuiltRoute> built;
    QMap<QUuid, WireCut> lengths;
    QMap<QString, double> fill;
    QStringList notes;
};
class Document;
QString wireNumber(const RouteGraph& graph, const RouteWire& wire);
Routing planRoutes(const PartModel& model, QUuid feature, PreparedPaths paths, double slack,
                   const std::optional<QSet<QUuid>>& wires = {}, bool replaceManual = false);
// Takes wires out of the plan of a graph, which stays as it is for others that share it.
void forgetWires(RouteGraph& graph, const QSet<QUuid>& wires);
void applyRoutes(Document& document, QUuid feature, Routing result);
nlohmann::json pathJson(const PreparedPaths& paths);
std::shared_ptr<const PreparedPaths> readPaths(const nlohmann::json& json);
} // namespace bl::doc
