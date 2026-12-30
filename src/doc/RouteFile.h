#pragma once

#include "doc/Route.h"

#include <nlohmann/json_fwd.hpp>

namespace bl::doc {

nlohmann::json cutJson(const route::CutOptions& cut);
route::CutOptions readCut(const nlohmann::json& data);
nlohmann::json routeJson(const RouteGraph& graph);
std::shared_ptr<const RouteGraph> readRoute(const nlohmann::json& data);

} // namespace bl::doc
