#include "doc/RouteFile.h"
#include "doc/RoutePlan.h"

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

json cutJson(const route::CutOptions& cut) {
    auto j = json::object();
    if (cut.start) j["start"] = *cut.start;
    if (cut.end) j["end"] = *cut.end;
    if (cut.slack) j["slack"] = *cut.slack;
    if (cut.step) j["step"] = *cut.step;
    if (cut.moving) j["moving"] = *cut.moving;
    return j;
}

route::CutOptions readCut(const json& j) {
    if (!j.is_object()) throw std::invalid_argument("Check the wire length settings.");
    route::CutOptions cut;
    if (j.contains("start")) cut.start = j.at("start").get<double>();
    if (j.contains("end")) cut.end = j.at("end").get<double>();
    if (j.contains("slack")) cut.slack = j.at("slack").get<double>();
    if (j.contains("step")) cut.step = j.at("step").get<double>();
    if (j.contains("moving")) cut.moving = j.at("moving").get<bool>();
    route::Cut{}.apply(cut);
    return cut;
}

json routeJson(const RouteGraph& graph) {
    json data{{"individual", graph.individual}, {"wires", json::array()}, {"nodes", json::array()},
              {"segments", json::array()}};
    for (const auto& w : graph.wires) {
        json item{{"id", key(w.id)}, {"name", w.name.toStdString()}, {"source", w.source.toStdString()},
                  {"diameter", w.diameter}, {"fixedBend", w.fixedBend}};
        if (w.movingBend) item["movingBend"] = w.movingBend;
        if (w.cut != route::CutOptions{}) item["cut"] = cutJson(w.cut);
        if (w.colour) item["colour"] = w.colour->name().toStdString();
        if (w.stripe) item["stripe"] = w.stripe->name().toStdString();
        if (!w.colourCode.isEmpty()) item["colourCode"] = w.colourCode.toStdString();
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
        // A prepared clip keeps a snapshot for the warning and preview if it is taken out.
        if (n.connection.isNull() || !n.link.isNull() ||
            (graph.prepared && n.kind == Kind::Clip && n.direction)) {
            item["at"] = {n.at.X(), n.at.Y(), n.at.Z()};
            if (const auto& d = n.direction) item["direction"] = {d->X(), d->Y(), d->Z()};
            item["straight"] = n.straight;
            if (n.allowance) item["allowance"] = n.allowance;
        }
        data["nodes"].push_back(item);
    }
    for (const auto& s : graph.segments) {
        json item{{"id", key(s.id)}, {"smooth", s.smooth}, {"radius", s.radius}};
        for (auto node : s.nodes) item["nodes"].push_back(key(node));
        for (auto wire : s.wires) item["wires"].push_back(key(wire));
        data["segments"].push_back(item);
    }
    if (graph.prepared) data["paths"] = pathJson(*graph.prepared);
    if (const auto& snap = graph.snapshot) {
        const auto end = [](const HarnessEnd& e) {
            json path = json::array();
            for (const auto& id : e.component) path.push_back(key(id));
            json out{{"device",key(e.device)}, {"pin",key(e.pin)}, {"tag",e.tag.toStdString()},
                     {"part",e.partNumber.toStdString()}, {"number",e.number.toStdString()}, {"component",path}};
            if (!e.maker.isEmpty()) out["maker"] = e.maker.toStdString();
            return out;
        };
        auto& copy = data["snapshot"];
        copy = {{"project",key(snap->project)}, {"harness",key(snap->harness)}, {"name",snap->name.toStdString()},
                {"diameter",snap->fallbackDiameter}, {"rows",json::array()}};
        for (const auto& [wire, row] : snap->rows.asKeyValueRange())
            copy["rows"].push_back({{"wire",key(wire)}, {"number",row.number.toStdString()},
                                    {"cable",row.cable.toStdString()}, {"type",row.cableType.toStdString()},
                                    {"from",end(row.from)}, {"to",end(row.to)}});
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
        w.movingBend = item.value("movingBend", 0.);
        if (item.contains("cut")) w.cut = readCut(item.at("cut"));
        if (item.contains("colour")) w.colour = QColor(text(item.at("colour")));
        if (item.contains("stripe")) w.stripe = QColor(text(item.at("stripe")));
        if (item.contains("colourCode")) w.colourCode = text(item.at("colourCode"));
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
        if (n.connection.isNull() || !n.link.isNull() ||
            (n.kind == Kind::Clip && data.contains("paths") && item.contains("at"))) {
            const auto xyz = [](const json& v) { return gp_XYZ(v.at(0), v.at(1), v.at(2)); };
            n.at = gp_Pnt(xyz(item.at("at")));
            if (item.contains("direction")) n.direction = gp_Dir(xyz(item.at("direction")));
            n.straight = item.at("straight");
            n.allowance = item.value("allowance", 0.);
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
    if (data.contains("paths")) graph->prepared = readPaths(data.at("paths"));
    if (data.contains("snapshot")) {
        const auto& copy = data.at("snapshot");
        auto snap = std::make_shared<HarnessSnapshot>();
        snap->project = uuid(copy.at("project"));
        snap->harness = uuid(copy.at("harness"));
        snap->name = text(copy.at("name"));
        snap->fallbackDiameter = copy.at("diameter");
        const auto end = [](const json& e) {
            HarnessEnd out{uuid(e.at("device")), uuid(e.at("pin")), text(e.at("tag")), text(e.at("part")), text(e.at("number"))};
            if (e.contains("maker")) out.maker = text(e.at("maker"));
            for (const auto& id : e.at("component")) out.component.append(uuid(id));
            return out;
        };
        for (const auto& r : copy.at("rows"))
            snap->rows.insert(uuid(r.at("wire")), {text(r.at("number")), text(r.at("cable")), text(r.at("type")),
                                                   end(r.at("from")), end(r.at("to"))});
        graph->snapshot = std::move(snap);
    }
    return graph;
}

} // namespace bl::doc
