#include "doc/JsonRefs.h"

#include <QCoreApplication>

#include <spdlog/spdlog.h>

#include <cmath>

namespace bl::doc {

using nlohmann::json;

json xyz(const gp_XYZ& v) { return json::array({v.X(), v.Y(), v.Z()}); }
gp_XYZ toXyz(const json& j) { return gp_XYZ(j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>()); }

std::string notFinite(const json& j) {
    if (j.is_number_float()) {
        return std::isfinite(j.get<double>()) ? std::string() : std::string("a number");
    }
    if (j.is_structured()) {
        for (const auto& [key, value] : j.items()) {
            if (std::string found = notFinite(value); !found.empty()) {
                const auto name = value.is_object() ? value.find("name") : value.end();
                return (name != value.end() && name->is_string() ? name->get<std::string>() : key) + " / " + found;
            }
        }
    }
    return {};
}

bool allFinite(const json& model, QString* error) {
    const std::string found = notFinite(model);
    if (found.empty()) {
        return true;
    }
    spdlog::error("not saved: {} is not finite", found);
    if (error) {
        *error = QCoreApplication::translate("bl::doc", "It was not saved, because a value in it is not a finite number (%1) and "
                                                        "the file could not be opened again. Undo the last change and save again.")
                     .arg(QString::fromStdString(found));
    }
    return false;
}

json faceRefJson(const kernel::FaceRef& r) {
    const kernel::FaceSignature& s = r.signature;
    json j{{"name", r.name},
           {"surface", s.surface},
           {"centroid", xyz(s.centroid.XYZ())},
           {"normal", xyz(s.normal.XYZ())},
           {"planar", s.planar},
           {"area", s.area}};
    if (!r.also.empty()) {
        j["also"] = r.also;
    }
    if (!r.beside.empty()) {
        j["beside"] = r.beside;
    }
    if (r.twins > 0) {
        j["twins"] = r.twins;
    }
    if (r.outward) {
        j["outward"] = true;
    }
    return j;
}
kernel::FaceRef faceRefFrom(const json& j) {
    kernel::FaceRef r;
    r.name = j.value("name", std::string());
    r.signature.surface = j.value("surface", -1);
    r.signature.centroid = gp_Pnt(toXyz(j.at("centroid")));
    r.signature.normal = gp_Dir(toXyz(j.at("normal")));
    r.signature.planar = j.value("planar", false);
    r.signature.area = j.value("area", 0.0);
    r.also = j.value("also", std::vector<std::string>());
    r.beside = j.value("beside", std::vector<std::uint32_t>());
    r.twins = j.value("twins", 0);
    r.outward = j.value("outward", false);
    return r;
}

json edgeRefJson(const kernel::EdgeRef& r) {
    const kernel::EdgeSignature& s = r.signature;
    json j{{"faces", json::array({r.face1, r.face2})},
           {"curve", s.curve},
           {"middle", xyz(s.middle.XYZ())},
           {"direction", xyz(s.direction.XYZ())},
           {"straight", s.straight},
           {"length", s.length}};
    if (!r.also1.empty() || !r.also2.empty()) {
        j["also"] = json::array({r.also1, r.also2});
    }
    if (!r.beside.empty()) {
        j["beside"] = r.beside;
    }
    if (r.twins > 0) {
        j["twins"] = r.twins;
        j["offset"] = xyz(r.offset);
    }
    return j;
}
kernel::EdgeRef edgeRefFrom(const json& j) {
    kernel::EdgeRef r;
    const json& faces = j.at("faces");
    r.face1 = faces.at(0).get<std::string>();
    r.face2 = faces.at(1).get<std::string>();
    r.signature.curve = j.value("curve", -1);
    r.signature.middle = gp_Pnt(toXyz(j.at("middle")));
    r.signature.direction = gp_Dir(toXyz(j.at("direction")));
    r.signature.straight = j.value("straight", false);
    r.signature.length = j.value("length", 0.0);
    if (const auto also = j.find("also"); also != j.end()) {
        r.also1 = also->at(0).get<std::vector<std::string>>();
        r.also2 = also->at(1).get<std::vector<std::string>>();
    }
    r.beside = j.value("beside", std::vector<std::uint32_t>());
    if (const auto offset = j.find("offset"); offset != j.end()) {
        r.offset = toXyz(*offset);
        r.twins = j.value("twins", 0);
    }
    return r;
}

} // namespace bl::doc
