#pragma once

#include "doc/BoardShape.h"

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
}
inline void from_json(const nlohmann::json& j, BoardShape::Area& a) {
    j.at("boundary").get_to(a.boundary);
    j.at("bottom").get_to(a.bottom);
    if (j.contains("height")) a.height = j.at("height").get<int64_t>();
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BoardShape::Hole, name, at, diameter, plated)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BoardShape::Pin, number, signal, at)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BoardShape::Placement, reference, value, at, angle, bottom, height,
                                  low, high, body, pins)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BoardShape, outline, cutouts, thickness, holes, placements, areas)

inline QString boardModelFile(const QUuid& feature, size_t index) {
    return QStringLiteral("shapes/%1-%2.brep").arg(feature.toString(QUuid::WithoutBraces)).arg(index);
}

} // namespace bl::doc
