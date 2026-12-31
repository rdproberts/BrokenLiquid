#pragma once

#include "doc/Route.h"

#include <functional>

namespace bl::doc {

class Document;
using RouteAxes = QMap<std::pair<QUuid, QUuid>, gp_Dir>;

// Follow each wire's own segments, even where the whole graph has cycles.
// At a junction the departure of a through wire continues its arrival.
RouteAxes traceBranches(const RouteGraph& graph, BuiltRoute& built);
void measureBranches(const RouteGraph& graph, BuiltRoute& built);

QUuid divideRoute(RouteGraph& graph, const BuiltRoute& built, QUuid segment, double fraction,
                  const QString& splice = {}, double length = 0);
void slideJunction(RouteGraph& graph, const BuiltRoute& built, QUuid junction, QUuid segment,
                   double fraction);
void removeSplice(RouteGraph& graph, QUuid splice);
void addRouteWire(RouteGraph& graph, RouteWire wire, QUuid from, QUuid to,
                  const std::vector<QUuid>& via = {});
void pullBranch(RouteGraph& graph, const BuiltRoute& built, QUuid segment, double fraction, RouteNode end,
                QUuid wire);
void separateRun(RouteGraph& graph, QUuid segment, QUuid wire, RouteNode guide);
void joinRuns(RouteGraph& graph, QUuid keep, QUuid remove);
void dropRouteWires(RouteGraph& graph, const std::vector<QUuid>& wires); // from its runs, with what they alone used
void editRoute(Document& document, QUuid feature, RouteGraph graph,
               const std::function<void(PartModel&)>& link = {});

} // namespace bl::doc
