#pragma once

#include "doc/BoardConnectors.h"

#include <nlohmann/json.hpp>

// The snapshot is in the model JSON. PartFile stores the named solids as separate shapes.
namespace bl::planar {
inline void to_json(nlohmann::json& j, Point p) { j = {p.x, p.y}; }
inline void from_json(const nlohmann::json& j, Point& p) {
    j.at(0).get_to(p.x);
    j.at(1).get_to(p.y);
}
} // namespace bl::planar

namespace bl::doc {

inline void to_json(nlohmann::json& j, const BoardShape::Edge& e) {
    j = {{"id", e.id}, {"start", e.start}, {"end", e.end}};
    if (e.via) j["via"] = *e.via;
}
inline void from_json(const nlohmann::json& j, BoardShape::Edge& e) {
    j.at("id").get_to(e.id);
    j.at("start").get_to(e.start);
    j.at("end").get_to(e.end);
    if (j.contains("via")) e.via = j.at("via").get<planar::Point>();
}

inline void to_json(nlohmann::json& j, const BoardShape::Area& a) {
    j = {{"boundary", a.boundary}, {"bottom", a.bottom}};
    if (a.height) j["height"] = *a.height;
    if (a.kind != BoardShape::Area::Kind::Parts) j["kind"] = a.kind;
    if (a.both) j["both"] = true;
    if (!a.sketch.isNull()) j["sketch"] = a.sketch.toString().toStdString();
}
inline void from_json(const nlohmann::json& j, BoardShape::Area& a) {
    j.at("boundary").get_to(a.boundary);
    j.at("bottom").get_to(a.bottom);
    if (j.contains("height")) a.height = j.at("height").get<int64_t>();
    a.kind = j.value("kind", BoardShape::Area::Kind::Parts);
    a.both = j.value("both", false);
    if (j.contains("sketch")) a.sketch = QUuid(QString::fromStdString(j.at("sketch").get<std::string>()));
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BoardOptions, withParts, bottomUp, vias, minimumHeight,
                                               defaultHeight, heights, modelFolder, plate, idfLibrary)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BoardLink, path, checksum, modified, options, messages, libraryChecksum)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BoardShape::Hole, name, at, diameter, plated, sourceId, reference, owner)
inline void to_json(nlohmann::json& j, const BoardShape::Pin& p) {
    j = {{"number", p.number}, {"signal", p.signal}, {"at", p.at}};
    if (!p.name.empty()) j["name"] = p.name;
}
inline void from_json(const nlohmann::json& j, BoardShape::Pin& p) {
    j.at("number").get_to(p.number);
    j.at("signal").get_to(p.signal);
    j.at("at").get_to(p.at);
    p.name = j.value("name", std::string());
}
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BoardShape::Placement, reference, value, at, angle, bottom,
                                               height, low, high, body, pins, sourceId, kind, key, guessed, profile, offset)

inline void to_json(nlohmann::json& j, const BoardShape& board) {
    j = {{"outline", board.outline}, {"cutouts", board.cutouts}, {"thickness", board.thickness},
         {"holes", board.holes}, {"placements", board.placements}, {"areas", board.areas}};
    if (board.link) j["link"] = *board.link;
    if (!board.plateFaces.empty()) j["plateFaces"] = board.plateFaces;
    if (!board.showAreas) j["showAreas"] = false;
    for (const auto& [part, way] : board.connectors) j["connectors"][part] = boardWayNames.at(static_cast<std::size_t>(way));
}

inline void from_json(const nlohmann::json& j, BoardShape& board) {
    j.at("outline").get_to(board.outline);
    j.at("cutouts").get_to(board.cutouts);
    j.at("thickness").get_to(board.thickness);
    j.at("holes").get_to(board.holes);
    j.at("placements").get_to(board.placements);
    j.at("areas").get_to(board.areas);
    if (j.contains("link")) board.link = j.at("link").get<BoardLink>();
    if (j.contains("plateFaces")) j.at("plateFaces").get_to(board.plateFaces);
    board.showAreas = j.value("showAreas", true);
    if (j.contains("connectors")) {
        for (const auto& [part, way] : j.at("connectors").items()) {
            if (const auto known = boardWay(way.get<std::string>())) board.connectors[part] = *known;
        }
    }
}

inline QString boardModelFile(const QUuid& feature, size_t index) {
    return QStringLiteral("shapes/%1-%2.brep").arg(feature.toString(QUuid::WithoutBraces)).arg(index);
}

} // namespace bl::doc
