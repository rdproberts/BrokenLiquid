#include "doc/JsonRefs.h"

namespace bl::doc {

using nlohmann::json;

json xyz(const gp_XYZ& v) { return json::array({v.X(), v.Y(), v.Z()}); }
gp_XYZ toXyz(const json& j) { return gp_XYZ(j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>()); }

json faceRefJson(const kernel::FaceRef& r) {
    const kernel::FaceSignature& s = r.signature;
    return {{"name", r.name},
            {"surface", s.surface},
            {"centroid", xyz(s.centroid.XYZ())},
            {"normal", xyz(s.normal.XYZ())},
            {"planar", s.planar},
            {"area", s.area}};
}
kernel::FaceRef faceRefFrom(const json& j) {
    kernel::FaceRef r;
    r.name = j.value("name", std::string());
    r.signature.surface = j.value("surface", -1);
    r.signature.centroid = gp_Pnt(toXyz(j.at("centroid")));
    r.signature.normal = gp_Dir(toXyz(j.at("normal")));
    r.signature.planar = j.value("planar", false);
    r.signature.area = j.value("area", 0.0);
    return r;
}

json edgeRefJson(const kernel::EdgeRef& r) {
    const kernel::EdgeSignature& s = r.signature;
    return {{"faces", json::array({r.face1, r.face2})},
            {"curve", s.curve},
            {"middle", xyz(s.middle.XYZ())},
            {"direction", xyz(s.direction.XYZ())},
            {"straight", s.straight},
            {"length", s.length}};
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
    return r;
}

} // namespace bl::doc
