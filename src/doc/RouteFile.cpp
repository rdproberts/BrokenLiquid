#include "doc/RouteFile.h"

#include <nlohmann/json.hpp>

#include <QSet>

#include <algorithm>

namespace bl::doc {
namespace {

using nlohmann::json;
using Kind = RouteNode::Kind;
constexpr const char* kinds[] = {"free", "pin", "clip", "junction", "splice"};

std::string key(const QUuid& id) { return id.toString(QUuid::WithoutBraces).toStdString(); }

QUuid uuid(const json& value) {
    QUuid id(QString::fromStdString(value.get<std::string>()));
    if (id.isNull()) throw std::runtime_error("Missing route identifier.");
    return id;
}

QString text(const json& value) { return QString::fromStdString(value.get<std::string>()); }

} // namespace

json routeJson(const RouteGraph& graph) {
    json data{{"individual", graph.individual}, {"wires", json::array()}, {"nodes", json::array()},
              {"segments", json::array()}};
    for (const auto& w : graph.wires) {
        json item{{"id", key(w.id)}, {"name", w.name.toStdString()}, {"source", w.source.toStdString()},
                  {"diameter", w.diameter}, {"fixedBend", w.fixedBend}};
        if (w.colour) item["colour"] = w.colour->name().toStdString();
        if (w.stripe) item["stripe"] = w.stripe->name().toStdString();
        data["wires"].push_back(item);
    }
    for (const auto& n : graph.nodes) {
        json item{{"id", key(n.id)}, {"kind", kinds[static_cast<int>(n.kind)]}};
        if (n.kind == Kind::Splice) {
            item["spliceKind"] = n.spliceKind.toStdString();
            item["length"] = n.spliceLength;
            for (const auto& [a, b] : n.pairs) item["pairs"].push_back({key(a), key(b)});
        }
        if (!n.connection.isNull()) item["connection"] = key(n.connection);
        if (!n.link.isNull()) item["link"] = key(n.link);
        if (!n.pin.isEmpty()) item["pin"] = n.pin.toStdString();
        if (!n.link.isNull() && !n.pinName.isEmpty()) item["pinName"] = n.pinName.toStdString();
        // A local connection owns its position. Only links and independent points need coordinates.
        if (n.connection.isNull() || !n.link.isNull()) {
            item["at"] = {n.at.X(), n.at.Y(), n.at.Z()};
            if (const auto& d = n.direction) item["direction"] = {d->X(), d->Y(), d->Z()};
            item["straight"] = n.straight;
        }
        data["nodes"].push_back(item);
    }
    for (const auto& s : graph.segments) {
        json item{{"id", key(s.id)}, {"smooth", s.smooth}, {"radius", s.radius}};
        for (auto node : s.nodes) item["nodes"].push_back(key(node));
        for (auto wire : s.wires) item["wires"].push_back(key(wire));
        data["segments"].push_back(item);
    }
    return data;
}

std::shared_ptr<const RouteGraph> readRoute(const json& data) {
    auto graph = std::make_shared<RouteGraph>();
    graph->individual = data.at("individual");
    QSet<QUuid> seen;
    const auto unique = [&](const json& item) {
        auto id = uuid(item.at("id"));
        if (seen.contains(id)) throw std::runtime_error("Repeated route identifier.");
        seen.insert(id);
        return id;
    };
    for (const auto& item : data.at("wires")) {
        auto& w = graph->wires.emplace_back();
        w.id = unique(item);
        w.name = text(item.at("name"));
        w.source = text(item.at("source"));
        w.diameter = item.at("diameter");
        w.fixedBend = item.at("fixedBend");
        if (item.contains("colour")) w.colour = QColor(text(item.at("colour")));
        if (item.contains("stripe")) w.stripe = QColor(text(item.at("stripe")));
    }
    for (const auto& item : data.at("nodes")) {
        auto& n = graph->nodes.emplace_back();
        n.id = unique(item);
        auto k = std::ranges::find(kinds, item.at("kind").get<std::string>());
        if (k == std::end(kinds)) throw std::runtime_error("Unknown route guide.");
        n.kind = static_cast<Kind>(k - kinds);
        if (n.kind == Kind::Splice) {
            n.spliceKind = text(item.at("spliceKind"));
            n.spliceLength = item.at("length");
            if (item.contains("pairs"))
                for (const auto& pair : item.at("pairs")) n.pairs.emplace_back(uuid(pair.at(0)), uuid(pair.at(1)));
        }
        if (item.contains("connection")) n.connection = uuid(item.at("connection"));
        if (item.contains("link")) n.link = uuid(item.at("link"));
        if (item.contains("pin")) n.pin = text(item.at("pin"));
        if (item.contains("pinName")) n.pinName = text(item.at("pinName"));
        if (n.connection.isNull() || !n.link.isNull()) {
            const auto xyz = [](const json& v) { return gp_XYZ(v.at(0), v.at(1), v.at(2)); };
            n.at = gp_Pnt(xyz(item.at("at")));
            if (item.contains("direction")) n.direction = gp_Dir(xyz(item.at("direction")));
            n.straight = item.at("straight");
        }
    }
    for (const auto& item : data.at("segments")) {
        auto& s = graph->segments.emplace_back();
        s.id = unique(item);
        s.smooth = item.at("smooth");
        s.radius = item.at("radius");
        for (const auto& node : item.at("nodes")) s.nodes.push_back(uuid(node));
        for (const auto& wire : item.at("wires")) s.wires.push_back(uuid(wire));
    }
    return graph;
}

} // namespace bl::doc
