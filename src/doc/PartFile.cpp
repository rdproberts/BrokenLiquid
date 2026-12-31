#include "doc/PartFile.h"
#include "doc/PointFile.h"

#include "bl/Version.h"
#include "doc/Archive.h"
#include "doc/BoardShapeFile.h"
#include "doc/RouteFile.h"
#include "doc/BoardFit.h"
#include "doc/Configurations.h"
#include "doc/Connection.h"
#include "doc/JsonRefs.h"
#include "doc/Rebuild.h"
#include "doc/SheetRules.h"
#include "doc/StoredBuild.h"

#include <TopoDS.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BinTools.hxx>

#include <QDateTime>
#include <QFile>
#include <QFileInfo>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <set>
#include <sstream>

namespace bl::doc {
namespace {

using nlohmann::json;

std::string str(const QString& s) { return s.toStdString(); }

std::string surfaceKey(size_t kind) {
    std::string key = surfaceNames.at(kind);
    key[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(key[0])));
    return key;
}

// A primitive's kind in the file, and its counter: "box", "cylinder", ...
std::string primitiveKey(size_t kind) {
    std::string key = primitiveNames.at(kind);
    key[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(key[0])));
    return key;
}
QString qstr(const json& j, const char* key, const QString& fallback = {}) {
    return j.contains(key) ? QString::fromStdString(j.at(key).get<std::string>()) : fallback;
}
std::string idOf(const QUuid& id) { return id.toString(QUuid::WithoutBraces).toStdString(); }
QUuid uuid(const json& j, const char* key) {
    return j.contains(key) ? QUuid::fromString(QString::fromStdString(j.at(key).get<std::string>())) : QUuid();
}


void writeThin(json& j, const ThinParams& p) {
    if (p.enabled) {
        const auto side = p.side == ThinSide::Both ? "both" : p.side == ThinSide::First ? "first" : "second";
        j["thin"] = {{"thickness", p.thickness}, {"side", side}, {"capEnds", p.capEnds}};
    }
}

ThinParams readThin(const json& j) {
    ThinParams p;
    if (j.contains("thin")) {
        const auto& thin = j.at("thin");
        p.enabled = true;
        p.thickness = thin.at("thickness").get<double>();
        const auto side = thin.value("side", "both");
        p.side = side == "first" ? ThinSide::First : side == "second" ? ThinSide::Second : ThinSide::Both;
        p.capEnds = thin.value("capEnds", false);
    }
    return p;
}

const char* endName(EndCondition e) {
    switch (e) {
    case EndCondition::Blind: return "blind";
    case EndCondition::ThroughAll: return "throughAll";
    case EndCondition::MidPlane: return "midPlane";
    case EndCondition::UpToVertex: return "upToVertex";
    case EndCondition::UpToSurface: return "upToSurface";
    }
    return "blind";
}
EndCondition endFrom(const std::string& s) {
    if (s == "throughAll") {
        return EndCondition::ThroughAll;
    }
    if (s == "midPlane") {
        return EndCondition::MidPlane;
    }
    if (s == "upToVertex") {
        return EndCondition::UpToVertex;
    }
    if (s == "upToSurface") {
        return EndCondition::UpToSurface;
    }
    return EndCondition::Blind;
}

const char* statusKey(sketch::SketchStatus s) {
    switch (s) {
    case sketch::SketchStatus::UnderDefined: return "under";
    case sketch::SketchStatus::FullyDefined: return "full";
    case sketch::SketchStatus::OverDefined: return "over";
    }
    return "under";
}
sketch::SketchStatus statusFrom(const std::string& s) {
    if (s == "full") {
        return sketch::SketchStatus::FullyDefined;
    }
    if (s == "over") {
        return sketch::SketchStatus::OverDefined;
    }
    return sketch::SketchStatus::UnderDefined;
}

json planeRefJson(const PlaneRef& r) {
    if (r.face) {
        return {{"face", faceRefJson(*r.face)}};
    }
    if (!r.feature.isNull()) {
        return {{"plane", idOf(r.feature)}};
    }
    return {{"standard", r.standard}};
}
PlaneRef planeRefFrom(const json& j) {
    PlaneRef r;
    if (j.contains("face")) {
        r.face = faceRefFrom(j.at("face"));
    }
    r.feature = uuid(j, "plane");
    r.standard = std::clamp(j.value("standard", 0), 0, 2);
    return r;
}


json axisRefJson(const AxisRef& r) {
    if (r.edge) {
        return {{"edge", edgeRefJson(*r.edge)}};
    }
    if (r.face) {
        return {{"face", faceRefJson(*r.face)}};
    }
    if (!r.feature.isNull()) {
        return {{"axis", idOf(r.feature)}};
    }
    return {{"standard", r.standard}};
}
AxisRef axisRefFrom(const json& j) {
    AxisRef r;
    if (j.contains("edge")) {
        r.edge = edgeRefFrom(j.at("edge"));
    }
    if (j.contains("face")) {
        r.face = faceRefFrom(j.at("face"));
    }
    r.feature = uuid(j, "axis");
    r.standard = std::clamp(j.value("standard", 0), 0, 2);
    return r;
}

const char* pointAtName(PointAt at) {
    switch (at) {
    case PointAt::Start: return "start";
    case PointAt::End: return "end";
    case PointAt::Middle: return "middle";
    case PointAt::Centre: return "centre";
    }
    return "middle";
}
PointAt pointAtFrom(const std::string& s) {
    return s == "start" ? PointAt::Start : s == "end" ? PointAt::End : s == "centre" ? PointAt::Centre : PointAt::Middle;
}
json pointRefJson(const PointRef& r) {
    if (r.edge) {
        return {{"edge", edgeRefJson(*r.edge)},
                {"at", pointAtName(r.at)},
                {"hint", json::array({r.hint[0], r.hint[1], r.hint[2]})}};
    }
    if (r.face) {
        return {{"face", faceRefJson(*r.face)}};
    }
    if (!r.feature.isNull()) {
        return {{"point", idOf(r.feature)}};
    }
    return json::object();
}
PointRef pointRefFrom(const json& j) {
    PointRef r;
    if (j.contains("edge")) {
        r.edge = edgeRefFrom(j.at("edge"));
        r.at = pointAtFrom(j.value("at", std::string("middle")));
        if (j.contains("hint")) {
            const json& h = j.at("hint");
            r.hint = {h.at(0).get<double>(), h.at(1).get<double>(), h.at(2).get<double>()};
        }
    }
    if (j.contains("face")) {
        r.face = faceRefFrom(j.at("face"));
    }
    r.feature = uuid(j, "point");
    return r;
}

void putPlace(json& j, const PointParams& p) {
    j["kind"] = p.kind == PointKind::Reference ? "reference" : "coordinates";
    j["ref"] = pointRefJson(p.ref);
    j["xyz"] = json::array({p.x, p.y, p.z});
}
PointParams placeFrom(const json& j) {
    PointParams p;
    p.kind = j.value("kind", std::string("coordinates")) == "reference" ? PointKind::Reference : PointKind::Coordinates;
    p.ref = pointRefFrom(j.value("ref", json::object()));
    const json xyz = j.value("xyz", json::array({0.0, 0.0, 0.0}));
    p.x = xyz.at(0).get<double>();
    p.y = xyz.at(1).get<double>();
    p.z = xyz.at(2).get<double>();
    return p;
}

json headingJson(const Heading& h) {
    json j{{"along", h.along}, {"flip", h.flip}};
    if (h.ref) {
        j["ref"] = axisRefJson(*h.ref);
    }
    return j;
}
Heading headingFrom(const json& j) {
    Heading h;
    h.along = j.at("along").get<std::array<double, 3>>();
    h.flip = j.value("flip", false);
    if (j.contains("ref")) {
        h.ref = axisRefFrom(j.at("ref"));
    }
    return h;
}

void connectionJson(json& j, const ConnectionParams& p) {
    j["type"] = "connection";
    j["kind"] = p.kind == ConnectionKind::Clip ? "clip" : "pins";
    putPlace(j["at"], p.at);
    j["out"] = headingJson(p.out);
    j["up"] = headingJson(p.up);
    j["straight"] = p.straight;
    if (p.allowance) j["allowance"] = p.allowance;
    if (p.kind == ConnectionKind::Clip) {
        j["largest"] = p.largest;
        return;
    }
    j["perRow"] = p.perRow;
    j["rows"] = p.rows;
    putPlace(j["corner"], p.corner);
    j["order"] = pinOrderNames[static_cast<size_t>(p.order)];
    j["first"] = p.firstNumber;
    for (const auto& s : p.seats) j["seats"].push_back({s.row, s.column, s.offset});
    if (p.onEnds) j["onEnds"] = true;
    j["pins"] = json::array();
    for (const PinData& pin : p.pins) {
        json one = json::object();
        const auto put = [&one](const char* key, const QString& text) {
            if (!text.isEmpty()) {
                one[key] = str(text);
            }
        };
        put("number", pin.number);
        put("name", pin.name);
        put("signal", pin.signal);
        j["pins"].push_back(std::move(one));
    }
}
ConnectionParams connectionFrom(const json& j) {
    ConnectionParams p;
    p.kind = j.value("kind", std::string("pins")) == "clip" ? ConnectionKind::Clip : ConnectionKind::Pins;
    p.at = placeFrom(j.at("at"));
    p.out = headingFrom(j.at("out"));
    p.up = headingFrom(j.at("up"));
    p.straight = j.value("straight", p.straight);
    p.allowance = j.value("allowance", 0.);
    p.largest = j.value("largest", 0.0);
    p.perRow = j.value("perRow", 1);
    p.rows = j.value("rows", 1);
    p.corner = placeFrom(j.value("corner", json::object()));
    const auto order = std::ranges::find(pinOrderNames, j.value("order", std::string(pinOrderNames[0])));
    p.order = order == pinOrderNames.end() ? PinOrder::AlongRows : static_cast<PinOrder>(order - pinOrderNames.begin());
    p.firstNumber = j.value("first", 1);
    for (const auto& s : j.value("seats", json::array()))
        p.seats.push_back({s.at(0).get<int>(), s.at(1).get<int>(), s.at(2).get<std::array<double, 3>>()});
    p.onEnds = j.value("onEnds", false);
    for (const json& pin : j.value("pins", json::array())) {
        p.pins.push_back({qstr(pin, "number"), qstr(pin, "name"), qstr(pin, "signal")});
    }
    return p;
}

json idsJson(const std::vector<QUuid>& ids) {
    json out = json::array();
    for (const QUuid& id : ids) {
        out.push_back(idOf(id));
    }
    return out;
}
std::vector<QUuid> idsFrom(const json& j, const char* key) {
    std::vector<QUuid> out;
    if (j.contains(key)) {
        for (const json& id : j.at(key)) {
            out.push_back(QUuid::fromString(QString::fromStdString(id.get<std::string>())));
        }
    }
    return out;
}

json edgesJson(const std::vector<kernel::EdgeRef>& edges) {
    json out = json::array();
    for (const kernel::EdgeRef& e : edges) {
        out.push_back(edgeRefJson(e));
    }
    return out;
}
// The faces and features a fillet or chamfer takes whole (only written when there are some).
void wholeItemsJson(json& j, const std::vector<kernel::FaceRef>& faces, const std::vector<QUuid>& features) {
    if (!faces.empty()) {
        json out = json::array();
        for (const kernel::FaceRef& r : faces) {
            out.push_back(faceRefJson(r));
        }
        j["faces"] = out;
    }
    if (!features.empty()) {
        j["features"] = idsJson(features);
    }
}
std::vector<kernel::FaceRef> facesFrom(const json& j) {
    std::vector<kernel::FaceRef> out;
    if (j.contains("faces")) {
        for (const json& r : j.at("faces")) {
            out.push_back(faceRefFrom(r));
        }
    }
    return out;
}

std::vector<kernel::EdgeRef> edgesFrom(const json& j) {
    std::vector<kernel::EdgeRef> out;
    if (j.contains("edges")) {
        for (const json& e : j.at("edges")) {
            out.push_back(edgeRefFrom(e));
        }
    }
    return out;
}

QByteArray shapeBytes(const TopoDS_Shape& shape) {
    std::ostringstream out(std::ios::binary);
    BinTools::Write(shape, out);
    if (!out) {
        return {};
    }
    const std::string s = out.str();
    return QByteArray(s.data(), static_cast<qsizetype>(s.size()));
}
// The B-rep as text, a line each (plain-text part files).
json shapeLines(const TopoDS_Shape& shape) {
    std::ostringstream out;
    BRepTools::Write(shape, out, false, false, TopTools_FormatVersion_CURRENT);
    json lines = json::array();
    std::istringstream in(out.str());
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}
TopoDS_Shape shapeFrom(const QByteArray& bytes) {
    std::istringstream in(std::string(bytes.constData(), static_cast<size_t>(bytes.size())), std::ios::binary);
    TopoDS_Shape shape;
    if (bytes.trimmed().startsWith("DBRep_DrawableShape") || bytes.trimmed().startsWith("CASCADE Topology")) {
        BRep_Builder builder;
        BRepTools::Read(shape, in, builder); // from a plain-text part file
    } else {
        BinTools::Read(shape, in);
    }
    return shape;
}

// A plain-text part file as the entries its ZIP form would have; nullopt if `path` is not one (it
// does not start with "{"). Throws when it starts like one but is damaged.
std::map<QString, QByteArray> entriesOfText(const json& text);
std::optional<std::map<QString, QByteArray>> plainTextEntries(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const QByteArray start = file.peek(64).trimmed();
    if (!start.startsWith('{')) {
        return std::nullopt;
    }
    return entriesOfText(json::parse(file.readAll().toStdString()));
}
std::map<QString, QByteArray> entriesOfText(const json& text) {
    std::map<QString, QByteArray> entries;
    json manifest = json::object();
    for (const char* key : {"format", "type", "schema", "app", "build"}) {
        if (text.contains(key)) {
            manifest[key] = text.at(key);
        }
    }
    entries[QStringLiteral("manifest.json")] = QByteArray::fromStdString(manifest.dump());
    entries[QStringLiteral("model.json")] = QByteArray::fromStdString(text.value("model", json::object()).dump());
    const json files = text.value("files", json::object());
    for (const auto& [name, value] : files.items()) {
        QByteArray bytes;
        if (value.is_array()) {
            for (const json& line : value) {
                bytes += QByteArray::fromStdString(line.get<std::string>()) + '\n';
            }
        } else {
            bytes = QByteArray::fromBase64(QByteArray::fromStdString(value.at("base64").get<std::string>()));
        }
        entries[QString::fromStdString(name)] = bytes;
    }
    return entries;
}

// Brings model.json up to the current schema (one step per version). Links gained places inside sub-assemblies and
// coordinate systems in schema 2, which older files simply do not have.
void migrate(json& /*model*/, int /*fromSchema*/) {}

// The pieces a split or trim made, which keep their numbers by it.
json marksJson(const kernel::PieceMarks& marks) {
    json all = json::array();
    for (const kernel::PieceMark& m : marks) {
        json j{{"of", m.of}, {"number", m.number}, {"beside", m.beside}, {"centre", xyz(m.centre.XYZ())}, {"size", m.size}};
        if (m.overall > 0) {
            j["overall"] = m.overall;
        }
        all.push_back(std::move(j));
    }
    return all;
}
kernel::PieceMarks marksFrom(const json& feature) {
    kernel::PieceMarks marks;
    for (const json& j : feature.value("marks", json::array())) {
        kernel::PieceMark& m = marks.emplace_back();
        m.of = j.value("of", std::string());
        m.number = j.value("number", 0);
        m.overall = j.value("overall", 0);
        m.beside = j.value("beside", std::vector<std::uint32_t>());
        m.centre = gp_Pnt(toXyz(j.at("centre")));
        m.size = j.value("size", 0.0);
    }
    return marks;
}

// With `written` the plain text goes there, and nothing to a file.
bool write(const PartModel& part, const QString& path, QString* error, const QByteArray& thumbnail, bool plainText, bool withBuild,
           json* written);

} // namespace

nlohmann::json pointRecord(const ConnectionParams& params) {
    nlohmann::json j;
    connectionJson(j, params);
    return j;
}

ConnectionParams readPointRecord(const nlohmann::json& record) { return connectionFrom(record); }

bool savePart(const PartModel& part, const QString& path, QString* error, const QByteArray& thumbnail, bool plainText, bool withBuild) {
    return write(part, path, error, thumbnail, plainText, withBuild, nullptr);
}

nlohmann::json partText(const PartModel& part) {
    json text;
    QString error;
    if (!write(part, {}, &error, {}, true, false, &text)) {
        throw std::runtime_error(error.toStdString());
    }
    return text;
}

namespace {

bool write(const PartModel& part, const QString& path, QString* error, const QByteArray& thumbnail, bool plainText, bool withBuild,
           json* written) {
    std::optional<PartModel> base;
    if (const auto* row = configuration(part, part.activeConfiguration); row && !row->cells.empty()) {
        base.emplace(part);
        restoreBase(*base);
    }
    const auto& m = base ? *base : part;
    // Points kept beside this very file are not in it, nor counted.
    const auto isSeparateHere = [&path](const Feature& f) { return isSeparate(f, path); };
    const auto counted = [&](int count, ConnectionKind kind) {
        const auto separate = std::ranges::count_if(m.features, [&](const Feature& f) { return isSeparateHere(f) && f.connection.kind == kind; });
        return std::max(0, count - static_cast<int>(separate));
    };
    json model;
    if (m.configurations.size() != 1 || m.activeConfiguration != QStringLiteral("Default") ||
        !m.configurations.front().cells.empty()) {
        model["activeConfiguration"] = str(m.activeConfiguration);
        for (const auto& row : m.configurations) {
            json cells = json::object();
            for (auto it = row.cells.cbegin(); it != row.cells.cend(); ++it) {
                cells[str(it.key())] = str(it.value());
            }
            model["configurations"].push_back({{"name", str(row.name)}, {"cells", std::move(cells)}});
        }
    }
    if (!m.fileId.isNull()) {
        model["fileId"] = idOf(m.fileId);
    }
    model["units"] = {{"system", units::systemName(m.units.system)},
                      {"decimals", m.units.decimals},
                      {"angleDecimals", m.units.angleDecimals}};
    if (m.material.isSet()) {
        model["material"] = {{"name", m.material.name.toStdString()}, {"density", m.material.density}};
    }
    if (m.scene != Scene{}) {
        model["scene"] = sceneJson(m.scene);
    }
    if (m.scan) {
        model["pointCloud"] = packCloud(*m.scan).toBase64().toStdString();
    }
    if (m.color) {
        model["appearance"] = str(m.color->name(QColor::HexRgb));
    }
    for (auto it = m.sections.cbegin(); it != m.sections.cend(); ++it) {
        const auto& s = it.value();
        model["sections"].push_back({{"name", str(it.key())}, {"reference", int(s.reference)},
                                     {"origin", xyz(s.face.Location().XYZ())},
                                     {"normal", xyz(s.face.Axis().Direction().XYZ())},
                                     {"offset", s.offset}, {"flip", s.flip}, {"cap", s.cap}});
    }
    if (m.electrical != ElectricalData{} && !keptBeside(m.electrical, path)) {
        model["electrical"] = electricalJson(m.electrical);
    }
    if (!m.properties.empty()) {
        json properties = json::array();
        for (const CustomProperty& p : m.properties) {
            properties.push_back({{"name", str(p.name)}, {"value", str(p.value)}});
        }
        model["properties"] = properties;
    }
    if (!m.equations.empty()) {
        json equations = json::array();
        for (const Equation& eq : m.equations) {
            equations.push_back({{"target", eq.target.toStdString()}, {"expression", eq.expression.toStdString()}});
        }
        model["equations"] = equations;
    }
    model["counters"] = {{"import", m.importCount},   {"sketch", m.sketchCount},
                         {"extrude", m.extrudeCount}, {"cut", m.cutCount},
                         {"revolve", m.revolveCount}, {"revolveCut", m.revolveCutCount},
                         {"fillet", m.filletCount},   {"chamfer", m.chamferCount},
                         {"shell", m.shellCount},     {"draft", m.draftCount},
                         {"plane", m.planeCount},     {"mirror", m.mirrorCount},
                         {"linearPattern", m.linearPatternCount}, {"circularPattern", m.circularPatternCount},
                         {"hole", m.holeCount}, {"sweep", m.sweepCount}, {"sweepCut", m.sweepCutCount},
                         {"loft", m.loftCount}, {"loftCut", m.loftCutCount},
                         {"axis", m.axisCount}, {"point", m.pointCount},
                         {"combine", m.combineCount}, {"move", m.moveCount}, {"csys", m.csysCount},
                         {"connection", counted(m.connectionCount, ConnectionKind::Pins)}, {"clip", counted(m.clipCount, ConnectionKind::Clip)}};
    for (size_t i = 0; i < primitiveNames.size(); ++i) {
        model["counters"][primitiveKey(i)] = m.primitiveCounts[i];
    }
    for (size_t i = 0; i < surfaceNames.size(); ++i) {
        model["counters"][surfaceKey(i) + "Surface"] = m.surfaceCounts[i];
    }
    model["counters"]["curvePattern"] = m.curvePatternCount;
    model["counters"]["fillPattern"] = m.fillPatternCount;
    for (size_t i = 0; i < sheetKeys.size(); ++i) {
        if (m.sheetCounts[i]) {
            model["counters"][sheetKeys[i]] = m.sheetCounts[i];
        }
    }
    for (size_t i = 0; i < weldKeys.size(); ++i) {
        if (m.weldCounts[i]) {
            model["counters"][weldKeys[i]] = m.weldCounts[i];
        }
    }
    for (size_t i = 0; i < plasticKeys.size(); ++i) {
        if (m.plasticCounts[i]) {
            model["counters"][plasticKeys[i]] = m.plasticCounts[i];
        }
    }
    model["counters"]["rib"] = m.ribCount;
    model["counters"]["web"] = m.webCount;
    model["counters"]["dome"] = m.domeCount;
    model["counters"]["helix"] = m.helixCount;
    model["counters"]["spiral"] = m.spiralCount;
    model["counters"]["projectedCurve"] = m.projectedCount;
    model["counters"]["intersectionCurve"] = m.intersectionCount;
    model["counters"]["thread"] = m.threadCount;
    model["counters"]["emboss"] = m.embossCount;
    model["counters"]["engrave"] = m.engraveCount;
    model["counters"]["joint"] = m.jointCount;
    model["counters"]["dogbone"] = m.dogboneCount;
    model["counters"]["splitBody"] = m.splitBodyCount;
    model["counters"]["splitFace"] = m.splitFaceCount;
    model["counters"]["scale"] = m.scaleCount;
    for (size_t i = 0; i < faceEditKeys.size(); ++i) {
        if (m.faceEditCounts[i]) {
            model["counters"][faceEditKeys[i]] = m.faceEditCounts[i];
        }
    }
    if (m.boardCount) model["counters"]["board"] = m.boardCount;
    if (m.routeCount) model["counters"]["route"] = m.routeCount;
    if (const auto& d = m.routeDefaults) {
        model["routeDefaults"] = {{"project", d->project.toString().toStdString()},
                                  {"snapshot", cutJson(d->snapshot)}, {"harness", cutJson(d->harness)}};
    }
    if (m.openingsCount) model["counters"]["openings"] = m.openingsCount;
    const auto bar = m.features.begin() + std::clamp(m.rollback, 0, static_cast<int>(m.features.size()));
    model["rollback"] = m.rollback - static_cast<int>(std::count_if(m.features.begin(), bar, isSeparateHere));

    std::vector<std::pair<QString, QByteArray>> shapes;
    json features = json::array();
    for (const Feature& f : m.features) {
        if (isSeparateHere(f)) continue;
        json j{{"id", idOf(f.id)}, {"name", str(f.name)}, {"suppressed", f.suppressed}};
        if (!f.body.isNull()) {
            j["body"] = idOf(f.body);
        }
        if (f.boardFit) j["boardFit"] = boardFitJson(*f.boardFit);
        switch (f.type) {
        case FeatureType::Openings:
            j["type"] = "openings";
            j["wall"] = faceRefJson(f.plastic.face);
            break;
        case FeatureType::Route:
            if (!f.route) {
                if (error) *error = QObject::tr("The route has no data.");
                return false;
            }
            j["type"] = "route";
            j["graph"] = routeJson(*f.route);
            break;
        case FeatureType::Fitting: {
            if (!f.fitting) {
                if (error) *error = QObject::tr("The electrical part has no dimensions.");
                return false;
            }
            const auto& p = *f.fitting;
            j["type"] = "fitting";
            j["kind"] = str(p.kind);
            j["source"] = str(p.source);
            j["rows"] = p.rows;
            j["count"] = p.count;
            j["angled"] = p.angled;
            for (auto it = p.sizes.begin(); it != p.sizes.end(); ++it) j["sizes"][str(it.key())] = it.value();
            break;
        }
        case FeatureType::Board: {
            if (!f.board) {
                if (error) *error = QObject::tr("The board has no data.");
                return false;
            }
            j["type"] = "board";
            j["snapshot"] = *f.board;
            size_t index = 0;
            for (const auto& [name, shape] : f.board->models) {
                const auto file = boardModelFile(f.id, index++);
                shapes.emplace_back(file, shapeBytes(shape));
                if (shapes.back().second.isEmpty()) {
                    if (error) *error = QObject::tr("The board model %1 could not be written.").arg(QString::fromStdString(name));
                    return false;
                }
                j["models"][name] = str(file);
            }
            break;
        }
        case FeatureType::Import: {
            const QString file = QStringLiteral("shapes/%1.brep").arg(f.id.toString(QUuid::WithoutBraces));
            shapes.emplace_back(file, shapeBytes(f.import.shape));
            if (shapes.back().second.isEmpty()) {
                if (error) {
                    *error = QObject::tr("The imported body %1 could not be written.").arg(m.featureName(f));
                }
                return false;
            }
            j["type"] = "import";
            j["shape"] = str(file);
            j["sourceFile"] = str(f.import.sourceFile);
            j["bodyName"] = str(f.import.bodyName);
            break;
        }
        case FeatureType::Sketch: j["type"] = "sketch"; break;
        case FeatureType::Extrude: {
            const ExtrudeParams& p = f.extrude;
            j["type"] = "extrude";
            writeThin(j, p.thin);
            j["sketch"] = idOf(p.sketch);
            j["cut"] = p.cut;
            j["end"] = endName(p.end);
            j["depth"] = p.depth;
            j["reverse"] = p.reverse;
            j["direction2"] = p.direction2;
            j["depth2"] = p.depth2;
            j["merge"] = p.merge;
            if (p.end == EndCondition::UpToVertex) {
                j["upToPoint"] = pointRefJson(p.upToPoint);
            }
            if (p.end == EndCondition::UpToSurface) {
                j["upToPlane"] = planeRefJson(p.upToPlane);
                if (p.upToFace) {
                    j["upToFace"] = faceRefJson(*p.upToFace);
                } else if (!p.limitSurface.IsNull()) {
                    j["limitSurface"] = shapeBytes(p.limitSurface).toBase64().toStdString();
                }
            }
            j["draft"] = p.draft;
            if (p.cut) {
                j["flipSide"] = p.flipSide;
            }
            break;
        }
        case FeatureType::Revolve: {
            const RevolveParams& p = f.revolve;
            j["type"] = "revolve";
            writeThin(j, p.thin);
            j["sketch"] = idOf(p.sketch);
            j["cut"] = p.cut;
            j["axis"] = p.axis;
            if (p.axisRef) {
                j["axisRef"] = axisRefJson(*p.axisRef);
            }
            j["angle"] = p.angle;
            j["reverse"] = p.reverse;
            j["midPlane"] = p.midPlane;
            j["direction2"] = p.direction2;
            j["angle2"] = p.angle2;
            j["merge"] = p.merge;
            break;
        }
        case FeatureType::Fillet:
            j["type"] = "fillet";
            j["radius"] = f.fillet.radius;
            j["edges"] = edgesJson(f.fillet.edges);
            wholeItemsJson(j, f.fillet.faces, f.fillet.features);
            if (f.fillet.variable) {
                j["endRadius"] = f.fillet.endRadius;
            }
            if (f.fillet.setback) {
                j["setback"] = f.fillet.setbackDistance;
            }
            for (const auto& [key, set] : {std::pair{"faceSet1", &f.fillet.faceSet1}, std::pair{"faceSet2", &f.fillet.faceSet2}}) {
                if (!set->empty()) {
                    json out = json::array();
                    for (const kernel::FaceRef& r : *set) {
                        out.push_back(faceRefJson(r));
                    }
                    j[key] = out;
                }
            }
            break;
        case FeatureType::Chamfer: {
            const ChamferParams& p = f.chamfer;
            j["type"] = "chamfer";
            j["chamferType"] = p.type == ChamferType::TwoDistances    ? "twoDistances"
                               : p.type == ChamferType::AngleDistance ? "angleDistance"
                                                                      : "distance";
            j["distance"] = p.distance;
            j["distance2"] = p.distance2;
            j["angle"] = p.angle;
            j["flip"] = p.flip;
            j["edges"] = edgesJson(p.edges);
            wholeItemsJson(j, p.faces, p.features);
            break;
        }
        case FeatureType::FaceEdit: {
            const auto& p = f.faceEdit;
            j["type"] = "face-edit";
            j["kind"] = faceEditKeys.at(static_cast<size_t>(p.kind));
            wholeItemsJson(j, p.faces, {});
            j["distance"] = p.distance;
            j["dx"] = p.dx;
            j["dy"] = p.dy;
            j["dz"] = p.dz;
            j["angle"] = p.angle;
            j["axis"] = axisRefJson(p.axis);
            j["plane"] = planeRefJson(p.plane);
            j["surface"] = idOf(p.surface);
            j["heal"] = p.heal;
            j["tangent"] = p.tangent;
            break;
        }
        case FeatureType::Shell: {
            const ShellParams& p = f.shell;
            j["type"] = "shell";
            j["thickness"] = p.thickness;
            j["outward"] = p.outward;
            json faces = json::array();
            for (const kernel::FaceRef& r : p.faces) {
                faces.push_back(faceRefJson(r));
            }
            j["faces"] = faces;
            break;
        }
        case FeatureType::Draft: {
            const DraftParams& p = f.draft;
            j["type"] = "draft";
            j["angle"] = p.angle;
            j["reverse"] = p.reverse;
            if (!p.neutral.isNull()) {
                j["neutral"] = faceRefJson(p.neutral);
            }
            json faces = json::array();
            for (const kernel::FaceRef& r : p.faces) {
                faces.push_back(faceRefJson(r));
            }
            j["faces"] = faces;
            break;
        }
        case FeatureType::Rib: {
            const auto& p = f.rib;
            j["type"] = "rib";
            j["web"] = p.web;
            j["sketch"] = idOf(p.sketch);
            j["thickness"] = p.thickness;
            j["draft"] = p.draft;
            j["normal"] = p.normal;
            j["reverse"] = p.reverse;
            j["side"] = p.side == kernel::RibSide::First ? "first"
                        : p.side == kernel::RibSide::Second ? "second" : "both";
            break;
        }
        case FeatureType::Curve: {
            const CurveParams& p = f.curve;
            static const char* const kinds[] = {"helix", "spiral", "projected", "intersection"};
            static const char* const by[] = {"pitchAndTurns", "heightAndTurns", "heightAndPitch"};
            j["type"] = "curve";
            j["kind"] = kinds[static_cast<int>(p.kind)];
            if (p.kind != CurveKind::Intersection) {
                j["sketch"] = idOf(p.sketch);
            }
            if (p.kind == CurveKind::Helix || p.kind == CurveKind::Spiral) {
                j["by"] = by[static_cast<int>(p.by)];
                j["pitch"] = p.pitch;
                j["turns"] = p.turns;
                j["height"] = p.height;
                j["taper"] = p.taper;
                j["startAngle"] = p.startAngle;
                j["clockwise"] = p.clockwise;
                j["reverse"] = p.reverse;
            }
            const auto refs = [](const std::vector<kernel::FaceRef>& faces) {
                json list = json::array();
                for (const auto& ref : faces) {
                    list.push_back(faceRefJson(ref));
                }
                return list;
            };
            if (p.kind == CurveKind::Projected || p.kind == CurveKind::Intersection) {
                j["faces"] = refs(p.faces);
            }
            if (p.kind == CurveKind::Intersection) {
                if (p.plane) {
                    j["plane"] = planeRefJson(*p.plane);
                } else {
                    j["others"] = refs(p.others);
                }
            }
            break;
        }
        case FeatureType::Emboss: {
            const EmbossParams& p = f.emboss;
            j["type"] = "emboss";
            j["sketch"] = idOf(p.sketch);
            if (p.face) {
                j["face"] = faceRefJson(*p.face);
            }
            j["engrave"] = p.engrave;
            j["height"] = p.height;
            break;
        }
        case FeatureType::Thread: {
            const ThreadParams& p = f.thread;
            static const char* const families[] = {"metric", "metricFine", "unc", "unf", "pipe"};
            j["type"] = "thread";
            if (p.face) {
                j["face"] = faceRefJson(*p.face);
            }
            j["flip"] = p.flip;
            j["family"] = families[static_cast<int>(p.family)];
            j["size"] = p.size.toStdString();
            j["major"] = p.major;
            j["pitch"] = p.pitch;
            j["fullLength"] = p.fullLength;
            j["length"] = p.length;
            j["offset"] = p.offset;
            j["clearance"] = p.clearance;
            j["leftHand"] = p.leftHand;
            break;
        }
        case FeatureType::Joint: {
            const JointParams& p = f.joint;
            j["type"] = "joint";
            j["first"] = idOf(p.first);
            j["second"] = idOf(p.second);
            j["fingers"] = p.fingers;
            j["clearance"] = p.clearance;
            j["flip"] = p.flip;
            break;
        }
        case FeatureType::Dogbone:
            j["type"] = "dogbone";
            j["toolDiameter"] = f.dogbone.toolDiameter;
            j["faces"] = json::array();
            for (const auto& ref : f.dogbone.faces) {
                j["faces"].push_back(faceRefJson(ref));
            }
            break;
        case FeatureType::Dome:
            j["type"] = "dome";
            j["height"] = f.dome.height;
            j["continuous"] = f.dome.continuous;
            j["faces"] = json::array();
            for (const auto& ref : f.dome.faces) {
                j["faces"].push_back(faceRefJson(ref));
            }
            break;
        case FeatureType::SheetMetal: {
            const auto& p = f.sheet;
            j["type"] = "sheet-metal";
            j["kind"] = sheetKeys.at(static_cast<size_t>(p.kind));
            j["sketch"] = idOf(p.sketch);
            j["edges"] = edgesJson(p.edges);
            if (!p.fixed.isNull()) {
                j["fixed"] = faceRefJson(p.fixed);
            }
            for (const auto& face : p.bends) {
                j["unfold"].push_back(faceRefJson(face));
            }
            if (p.kind == SheetKind::Flat) {
                j["grain"] = p.grain;
            }
            if (p.kind == SheetKind::Base || p.kind == SheetKind::Convert) {
                j["rules"] = rulesJson(p.rules);
            }
            j["position"] = static_cast<int>(p.position);
            j["hem"] = static_cast<int>(p.hem);
            j["corner"] = static_cast<int>(p.corner);
            j["depth"] = p.depth;
            j["length"] = p.length;
            j["angle"] = p.angle;
            j["height"] = p.height;
            j["radius"] = p.radius;
            j["start"] = p.start;
            j["end"] = p.end;
            j["gap"] = p.gap;
            j["reverse"] = p.reverse;
            j["fixedOther"] = p.fixedOther;
            j["centred"] = p.centred;
            break;
        }
        case FeatureType::Weld: {
            const auto& p = f.weld;
            const auto& s = p.section;
            j["type"] = "weld";
            j["kind"] = weldKeys.at(static_cast<size_t>(p.kind));
            j["paths"] = idsJson(p.paths);
            j["section"] = {{"name", s.name}, {"shape", s.shape}, {"width", s.width}, {"height", s.height},
                            {"wall", s.wall}, {"flange", s.flange}, {"sketch", s.sketch},
                            {"corner", s.corner}, {"root", s.root}, {"toe", s.toe}};
            j["joint"] = std::array{"mitre", "first", "second", "separate"}.at(static_cast<size_t>(p.joint));
            j["member"] = idOf(p.member);
            j["other"] = idOf(p.other);
            j["start"] = p.start;
            if (p.face) {
                j["face"] = faceRefJson(*p.face);
            }
            j["angle"] = p.angle;
            j["x"] = p.x;
            j["y"] = p.y;
            j["gap"] = p.gap;
            j["thickness"] = p.thickness;
            j["inset"] = p.inset;
            j["chamfer"] = p.chamfer;
            j["size"] = p.size;
            j["position"] = p.position;
            break;
        }
        case FeatureType::Plastic: {
            const auto& p = f.plastic;
            j["type"] = "plastic";
            j["kind"] = plasticKeys.at(static_cast<size_t>(p.kind));
            if (!p.face.isNull()) {
                j["face"] = faceRefJson(p.face);
            }
            j["edges"] = edgesJson(p.edges);
            j["sketch"] = idOf(p.sketch);
            j["target"] = idOf(p.target);
            j["hook"] = idOf(p.hook);
            j["positions"] = p.positions;
            j["mode"] = static_cast<int>(p.mode);
            j["size"] = str(p.size);
            j["width"] = p.width;
            j["height"] = p.height;
            j["clearance"] = p.clearance;
            j["length"] = p.length;
            j["root"] = p.root;
            j["tip"] = p.tip;
            j["catchDepth"] = p.catchDepth;
            j["catchAngle"] = p.catchAngle;
            j["direction"] = p.direction;
            j["diameter"] = p.diameter;
            j["draft"] = p.draft;
            j["fillet"] = p.fillet;
            j["pinHeight"] = p.pinHeight;
            j["ribs"] = p.ribs;
            j["ribThickness"] = p.ribThickness;
            j["ribHeight"] = p.ribHeight;
            j["ribLength"] = p.ribLength;
            j["outside"] = p.outside;
            j["toWalls"] = p.toWalls;
            j["pin"] = p.pin;
            break;
        }
        case FeatureType::Primitive: {
            const PrimitiveParams& p = f.primitive;
            j["type"] = "primitive";
            j["kind"] = primitiveKey(static_cast<size_t>(p.kind));
            j["plane"] = planeRefJson(p.plane);
            j["x"] = p.x;
            j["y"] = p.y;
            j["angle"] = p.angle;
            j["reverse"] = p.reverse;
            j["cut"] = p.cut;
            j["merge"] = p.merge;
            for (const auto& dim : kernel::primitiveDimensions(p.kind)) {
                j["sizes"][dim.name] = p.*dim.value;
            }
            if (p.kind == PrimitiveKind::Spring) {
                j["leftHand"] = p.leftHand;
            } else if (p.kind == PrimitiveKind::Pipe) {
                j["path"] = idOf(p.path);
                j["edges"] = edgesJson(p.edges);
                j["followPath"] = p.followPath;
            }
            break;
        }
        case FeatureType::Surface: {
            const auto& p = f.surface;
            j["type"] = "surface";
            j["kind"] = surfaceKey(static_cast<size_t>(p.kind));
            j["sketches"] = idsJson(p.sketches);
            j["edges"] = edgesJson(p.edges);
            wholeItemsJson(j, p.faces, {});
            if (p.axis) {
                j["axis"] = axisRefJson(*p.axis);
            }
            j["line"] = p.line;
            j["length"] = p.length;
            j["back"] = p.back;
            j["angle"] = p.angle;
            j["reverse"] = p.reverse;
            j["keepNormal"] = p.keepNormal;
            j["ruled"] = p.ruled;
            if (!p.rails.empty()) {
                j["rails"] = idsJson(p.rails);
            }
            j["ruling"] = p.ruling == Ruling::Normal ? "normal" : p.ruling == Ruling::Tangent ? "tangent" : "direction";
            for (const auto& point : p.points) {
                j["points"].push_back(point.kind == PointKind::Reference
                                          ? pointRefJson(point.ref)
                                          : json::array({point.x, point.y, point.z}));
            }
            if (!p.bodies.empty()) {
                j["bodies"] = idsJson(p.bodies);
            }
            if (p.kind == SurfaceKind::Knit) {
                j["tolerance"] = p.tolerance;
                j["solid"] = p.solid;
            } else if (p.kind == SurfaceKind::Trim) {
                j["plane"] = planeRefJson(p.plane);
                j["cutter"] = idOf(p.cutter);
                j["pieces"] = p.pieces;
                if (!p.marks.empty()) {
                    j["marks"] = marksJson(p.marks);
                }
                j["remove"] = p.remove;
            } else if (p.kind == SurfaceKind::Boundary) {
                if (p.ends != RailEnds::Nearest) {
                    j["ends"] = p.ends == RailEnds::Same ? "same" : "opposite";
                }
            } else if (p.kind == SurfaceKind::Untrim) {
                j["holesOnly"] = p.holesOnly;
            } else if (p.kind == SurfaceKind::Extend) {
                j["linear"] = p.linear;
            } else if (p.kind == SurfaceKind::Thicken) {
                j["both"] = p.both;
                j["merge"] = p.merge;
                j["cut"] = p.cut;
            }
            break;
        }
        case FeatureType::Sweep: {
            const SweepParams& p = f.sweep;
            j["type"] = "sweep";
            j["profile"] = idOf(p.profile);
            j["path"] = idOf(p.path);
            j["keepNormal"] = p.keepNormal;
            j["cut"] = p.cut;
            j["merge"] = p.merge;
            break;
        }
        case FeatureType::Loft: {
            const LoftParams& p = f.loft;
            j["type"] = "loft";
            j["profiles"] = idsJson(p.profiles);
            if (!p.rails.empty()) {
                j["rails"] = idsJson(p.rails);
            }
            j["ruled"] = p.ruled;
            j["cut"] = p.cut;
            j["merge"] = p.merge;
            break;
        }
        case FeatureType::Hole: {
            const HoleParams& p = f.hole;
            j["type"] = "hole";
            j["sketch"] = idOf(p.sketch);
            j["kind"] = p.type == HoleType::Counterbore   ? "counterbore"
                        : p.type == HoleType::Countersink ? "countersink"
                        : p.type == HoleType::Tapped      ? "tapped"
                                                          : "simple";
            j["standard"] = p.standard == HoleStandard::Inch ? "inch" : "metric";
            j["diameter"] = p.diameter;
            j["throughAll"] = p.throughAll;
            j["depth"] = p.depth;
            j["tipAngle"] = p.tipAngle;
            j["counterboreDiameter"] = p.counterboreDiameter;
            j["counterboreDepth"] = p.counterboreDepth;
            j["countersinkDiameter"] = p.countersinkDiameter;
            j["countersinkAngle"] = p.countersinkAngle;
            j["reverse"] = p.reverse;
            if (p.type == HoleType::Tapped) {
                j["thread"] = p.thread.toStdString();
                j["threadDiameter"] = p.threadDiameter;
                j["threadPitch"] = p.threadPitch;
                j["threadThrough"] = p.threadThrough;
                j["threadDepth"] = p.threadDepth;
            }
            break;
        }
        case FeatureType::Pattern: {
            const PatternParams& p = f.pattern;
            j["type"] = "pattern";
            if (p.type == PatternType::Curve) {
                j["kind"] = "curve";
                j["sketch"] = idOf(p.sketch);
                j["edges"] = edgesJson(p.edges);
                j["equal"] = p.equal;
                j["turn"] = p.turn;
            } else if (p.type == PatternType::Fill) {
                j["kind"] = "fill";
                j["sketch"] = idOf(p.sketch);
                if (p.face) {
                    j["face"] = faceRefJson(*p.face);
                }
                j["layout"] = p.layout == FillLayout::Rings ? "rings"
                              : p.layout == FillLayout::Staggered ? "staggered" : "square";
                j["margin"] = p.margin;
                j["limitFill"] = p.limitFill;
            } else {
                j["kind"] = p.type == PatternType::Circular ? "circular" : "linear";
            }
            j["features"] = idsJson(p.features);
            j["bodies"] = idsJson(p.bodies);
            j["direction"] = axisRefJson(p.direction);
            j["reverse"] = p.reverse;
            j["spacing"] = p.spacing;
            j["angle"] = p.angle;
            j["count"] = p.count;
            j["useDirection2"] = p.useDirection2;
            j["direction2"] = axisRefJson(p.direction2);
            j["reverse2"] = p.reverse2;
            j["spacing2"] = p.spacing2;
            j["count2"] = p.count2;
            j["merge"] = p.merge;
            j["skip"] = p.skip;
            break;
        }
        case FeatureType::Mirror: {
            const MirrorParams& p = f.mirror;
            j["type"] = "mirror";
            j["plane"] = planeRefJson(p.plane);
            json bodies = json::array();
            for (const QUuid& b : p.bodies) {
                bodies.push_back(idOf(b));
            }
            j["bodies"] = bodies;
            j["merge"] = p.merge;
            wholeItemsJson(j, p.faces, p.features);
            break;
        }
        case FeatureType::Plane: {
            const PlaneParams& p = f.plane;
            static const char* const kinds[] = {"offset", "angle", "threePoints", "parallelAtPoint", "normalToCurve",
                                                "midPlane"};
            j["type"] = "plane";
            j["kind"] = kinds[static_cast<int>(p.kind)];
            j["base"] = planeRefJson(p.base);
            j["distance"] = p.distance;
            j["flip"] = p.flip;
            j["axis"] = axisRefJson(p.axis);
            j["angle"] = p.angle;
            j["point1"] = pointRefJson(p.point1);
            j["point2"] = pointRefJson(p.point2);
            j["point3"] = pointRefJson(p.point3);
            j["plane2"] = planeRefJson(p.plane2);
            break;
        }
        case FeatureType::Axis: {
            const AxisParams& p = f.axis;
            j["type"] = "axis";
            j["kind"] = p.kind == AxisKind::TwoPlanes ? "twoPlanes" : p.kind == AxisKind::TwoPoints ? "twoPoints" : "reference";
            j["ref"] = axisRefJson(p.ref);
            j["plane1"] = planeRefJson(p.plane1);
            j["plane2"] = planeRefJson(p.plane2);
            j["point1"] = pointRefJson(p.point1);
            j["point2"] = pointRefJson(p.point2);
            break;
        }
        case FeatureType::Combine: {
            const CombineParams& p = f.combine;
            j["type"] = "combine";
            j["op"] = p.op == CombineOp::Subtract ? "subtract" : p.op == CombineOp::Common ? "common" : "add";
            j["target"] = idOf(p.target);
            j["tools"] = idsJson(p.tools);
            j["keepTools"] = p.keepTools;
            break;
        }
        case FeatureType::SplitBody:
        case FeatureType::SplitFace: {
            const auto& p = f.split;
            j["type"] = f.type == FeatureType::SplitBody ? "splitBody" : "splitFace";
            j["plane"] = planeRefJson(p.plane);
            j["sketch"] = idOf(p.sketch);
            j["bodies"] = idsJson(p.bodies);
            j["keep"] = p.keep;
            if (!p.marks.empty()) {
                j["marks"] = marksJson(p.marks);
            }
            j["faces"] = json::array();
            for (const auto& face : p.faces) {
                j["faces"].push_back(faceRefJson(face));
            }
            break;
        }
        case FeatureType::Scale: {
            const auto& p = f.scale;
            j["type"] = "scale";
            j["bodies"] = idsJson(p.bodies);
            j["aboutMass"] = p.aboutMass;
            j["origin"] = pointRefJson(p.point.ref);
            j["coordinates"] = p.point.kind == PointKind::Coordinates;
            j["point"] = {p.point.x, p.point.y, p.point.z};
            j["uniform"] = p.uniform;
            j["factors"] = {p.x, p.y, p.z};
            break;
        }
        case FeatureType::Move: {
            const MoveParams& p = f.move;
            j["type"] = "move";
            j["bodies"] = idsJson(p.bodies);
            j["translate"] = json::array({p.dx, p.dy, p.dz});
            j["axis"] = axisRefJson(p.axis);
            j["angle"] = p.angle;
            j["copy"] = p.copy;
            break;
        }
        case FeatureType::Csys: {
            const CsysParams& p = f.csys;
            j["type"] = "csys";
            j["origin"] = pointRefJson(p.origin);
            j["x"] = axisRefJson(p.xAxis);
            j["z"] = axisRefJson(p.zAxis);
            j["flipX"] = p.flipX;
            j["flipZ"] = p.flipZ;
            break;
        }
        case FeatureType::Connection: connectionJson(j, f.connection); break;
        case FeatureType::Point:
            j["type"] = "point";
            putPlace(j, f.point);
            break;
        case FeatureType::Unknown: {
            // Written back as read; only what any feature has (name, suppression) can have changed.
            json stored = json::parse(f.unknown.data, nullptr, false);
            if (!stored.is_object()) {
                stored = json{{"type", f.unknown.type}};
            }
            stored.update(j);
            j = std::move(stored);
            break;
        }
        }
        features.push_back(j);
    }
    model["features"] = features;
    for (const auto& r : m.external) {
        json item{{"id", idOf(r.id)}, {"feature", idOf(r.feature)}, {"assembly", idOf(r.assembly)},
                  {"owner", idOf(r.owner)}, {"source", idOf(r.source)}, {"sourceFile", idOf(r.sourceFile)},
                  {"component", str(r.component)}, {"frozen", r.frozen}};
        for (const auto& step : r.inside) {
            item["inside"].push_back({{"component", idOf(step.component)}, {"file", idOf(step.file)}});
        }
        if (!r.datum.feature.isNull()) {
            item["datum"] = idOf(r.datum.feature);
            item["element"] = r.datum.element;
            item["datumName"] = str(r.datumName);
        }
        if (r.kind == ExternalReference::Kind::BoardFit) {
            item["boardFit"] = true;
        } else if (r.kind == ExternalReference::Kind::Route) {
            item["route"] = true;
        } else if (r.kind == ExternalReference::Kind::Projection) {
            item["edges"] = edgesJson(r.edges);
            item["curves"] = r.curves;
            item["offset"] = r.offset;
            if (!r.face.isNull()) {
                item["loops"] = faceRefJson(r.face);
            }
        } else if (!r.face.isNull()) {
            item["face"] = faceRefJson(r.face);
            item["limit"] = r.kind == ExternalReference::Kind::Limit;
        } else {
            item["standard"] = r.standard;
            item["plane"] = idOf(r.plane);
        }
        model["external"].push_back(std::move(item));
    }

    json sketches = json::array();
    for (const SketchFeature& s : m.sketches) {
        json j{{"id", idOf(s.id)},
               {"name", str(s.name)},
               {"planeName", str(s.planeName)},
               {"plane",
                {{"origin", xyz(s.plane.Location().XYZ())},
                 {"normal", xyz(s.plane.Direction().XYZ())},
                 {"x", xyz(s.plane.XDirection().XYZ())}}},
               {"visible", s.visible},
               {"status", statusKey(s.status)},
               {"sketch", s.sketch.toJson()}};
        if (s.face) {
            j["face"] = faceRefJson(*s.face);
        }
        if (!s.onPlane.isNull()) {
            j["onPlane"] = idOf(s.onPlane);
        }
        sketches.push_back(j);
    }
    model["sketches"] = sketches;

    const auto bodyJson = [](const Body& b) {
        json j{{"id", idOf(b.id)}, {"name", str(b.name)}, {"visible", b.visible}};
        if (b.color) {
            j["color"] = str(b.color->name(QColor::HexRgb));
        }
        if (!b.faceColors.empty()) {
            json faces = json::array();
            for (const auto& [face, color] : b.faceColors) {
                faces.push_back({{"face", faceRefJson(face)}, {"color", str(color.name(QColor::HexRgb))}});
            }
            j["faceColors"] = faces;
        }
        return j;
    };
    json bodies = json::array();
    for (const Body& b : m.bodies) {
        bodies.push_back(bodyJson(b));
    }
    model["bodies"] = bodies;
    if (!m.awayBodies.empty()) {
        json away = json::array();
        for (const Body& b : m.awayBodies) {
            json j = bodyJson(b);
            j["feature"] = idOf(b.feature);
            away.push_back(std::move(j));
        }
        model["awayBodies"] = away;
    }
    if (!m.addonData.empty()) {
        if (json addons = json::parse(m.addonData, nullptr, false); !addons.is_discarded()) {
            model["addons"] = std::move(addons);
        }
    }

    const json manifest{{"format", "BrokenLiquid"},
                        {"type", "part"},
                        {"schema", std::ranges::any_of(m.external, [](const auto& link) {
                             return !link.inside.empty() || !link.datum.feature.isNull() ||
                                    link.kind == ExternalReference::Kind::Route ||
                                    link.kind == ExternalReference::Kind::BoardFit; // schema 1 would take it for a plane
                         }) ? kPartSchema : 1},
                        {"app", kVersion},
                        {"build", kBuildId},
                        {"saved", str(QDateTime::currentDateTimeUtc().toString(Qt::ISODate))}};

    if (!allFinite(model, error)) {
        return false;
    }
    for (const SketchFeature& s : m.sketches) {
        if (const std::string why = s.sketch.problem(); !why.empty()) {
            spdlog::error("not saved: {}: {}", s.name.toStdString(), why);
            if (error) {
                *error = QObject::tr("It was not saved, because %1 is not valid (%2) and the file could not be opened again. Undo the "
                            "last change and save again.")
                             .arg(s.name, QString::fromStdString(why));
            }
            return false;
        }
    }

    if (plainText) {
        // One JSON document, keys sorted, nothing about when it was saved: the same part is the same
        // file, and a change shows as the lines it changed.
        json text = manifest;
        text.erase("saved");
        text.erase("build"); // changes with every build; "app" says which version wrote it
        text["model"] = model;
        json files = json::object();
        for (const Feature& f : m.features) {
            if (f.type == FeatureType::Import) {
                files[QStringLiteral("shapes/%1.brep").arg(f.id.toString(QUuid::WithoutBraces)).toStdString()] =
                    shapeLines(f.import.shape);
            } else if (f.type == FeatureType::Board && f.board) {
                size_t index = 0;
                for (const auto& solid : f.board->models) {
                    files[str(boardModelFile(f.id, index++))] = shapeLines(solid.second);
                }
            }
        }
        for (const auto& [name, bytes] : m.addonFiles) {
            files[name.toStdString()] = {{"base64", bytes.toBase64().toStdString()}};
        }
        if (!files.empty()) {
            text["files"] = files;
        }
        if (written) {
            *written = std::move(text);
            return true;
        }
        if (!writeFileSafely(path, QByteArray::fromStdString(text.dump(2) + "\n"), error)) {
            return false;
        }
        spdlog::info("saved part {} as text ({} features)", path.toStdString(), m.features.size());
        return savePoints(m, path, error);
    }
    ArchiveEntries entries{{QStringLiteral("manifest.json"), QByteArray::fromStdString(manifest.dump(2))},
                           {QStringLiteral("model.json"), QByteArray::fromStdString(model.dump(1))}};
    entries.insert(entries.end(), shapes.begin(), shapes.end());
    entries.insert(entries.end(), m.addonFiles.begin(), m.addonFiles.end());
    if (!thumbnail.isEmpty()) {
        entries.emplace_back(QString::fromLatin1(kThumbnailEntry), thumbnail);
    }
    // The cache must describe exactly the features stored in this file.
    if (withBuild && !base && features.size() == m.features.size()) {
        if (const QByteArray built = packBuild(part, entries[1].second); !built.isEmpty()) {
            entries.emplace_back(QString::fromLatin1(kBuiltEntry), built);
        }
    }
    if (!writeArchive(path, entries, error)) {
        return false;
    }
    spdlog::info("saved part {} ({} features)", path.toStdString(), m.features.size());
    return savePoints(m, path, error);
}

LoadedPart read(std::map<QString, QByteArray> archive, const QString& path, bool plainText);

} // namespace

std::optional<std::map<QString, QByteArray>> readPartEntries(const QString& path) {
    try {
        if (std::optional<std::map<QString, QByteArray>> text = plainTextEntries(path)) {
            return text;
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return readArchive(path);
}

LoadedPart loadPart(const QString& path) {
    LoadedPart out;
    std::optional<std::map<QString, QByteArray>> archive;
    try {
        archive = plainTextEntries(path);
    } catch (const std::exception& e) {
        out.error = QObject::tr("%1 could not be read: %2").arg(QFileInfo(path).fileName(), readProblem(e));
        return out;
    }
    const bool plainText = archive.has_value();
    QString damaged;
    if (!archive) {
        archive = readArchive(path, &damaged);
    }
    if (!archive) {
        out.error = !damaged.isEmpty() ? damaged : QObject::tr("%1 is not a BrokenLiquid part file.").arg(QFileInfo(path).fileName());
        return out;
    }
    return read(std::move(*archive), path, plainText);
}

LoadedPart partFrom(const nlohmann::json& text) { return read(entriesOfText(text), {}, true); }

namespace {

LoadedPart read(std::map<QString, QByteArray> archive, const QString& path, bool plainText) {
    LoadedPart out;
    out.plainText = plainText;
    const auto entry = [&archive](const QString& name) {
        const auto it = archive.find(name);
        return it == archive.end() ? QByteArray() : it->second;
    };
    try {
        const json manifest = json::parse(entry(QStringLiteral("manifest.json")).toStdString());
        if (manifest.value("format", std::string()) != "BrokenLiquid" || manifest.value("type", std::string()) != "part") {
            out.error = QObject::tr("%1 is not a BrokenLiquid part file.").arg(QFileInfo(path).fileName());
            return out;
        }
        const int schema = manifest.value("schema", 0);
        if (schema > kPartSchema) {
            out.error = QObject::tr("%1 was made with a newer version of BrokenLiquid (%2). Update to open it.")
                            .arg(QFileInfo(path).fileName(), QString::fromStdString(manifest.value("app", std::string("?"))));
            return out;
        }
        json model = json::parse(entry(QStringLiteral("model.json")).toStdString());
        migrate(model, schema);

        PartModel& m = out.model;
        if (model.contains("scene")) {
            m.scene = doc::sceneFrom(model.at("scene"));
        }
        if (const QUuid id = uuid(model, "fileId"); !id.isNull()) {
            m.fileId = id; // files from before file ids keep the one the model was given
        }
        const json& u = model.at("units");
        m.units.system = units::systemFromName(u.value("system", std::string("mm"))).value_or(UnitSystem::Millimetre);
        m.units.decimals = u.value("decimals", 2);
        m.units.angleDecimals = u.value("angleDecimals", 2);
        if (model.contains("pointCloud")) {
            m.scan = unpackCloud(QByteArray::fromBase64(QByteArray::fromStdString(
                model.at("pointCloud").get<std::string>()), QByteArray::AbortOnBase64DecodingErrors));
        }
        if (model.contains("material")) {
            const json& mat = model.at("material");
            m.material.name = QString::fromStdString(mat.value("name", std::string()));
            m.material.density = mat.value("density", 0.0);
            if (!m.material.isSet()) {
                m.material = {};
            }
        }
        for (const auto& item : model.value("sections", json::array())) {
            SectionSpec s;
            const int ref = item.at("reference").get<int>();
            if (ref < SectionSpec::Front || ref > SectionSpec::Face) {
                throw std::runtime_error("Unknown section plane.");
            }
            s.reference = static_cast<SectionSpec::Reference>(ref);
            s.face = gp_Pln(gp_Pnt(toXyz(item.at("origin"))), gp_Dir(toXyz(item.at("normal"))));
            s.offset = item.value("offset", 0.0);
            s.flip = item.value("flip", false);
            s.cap = item.value("cap", true);
            m.sections.insert(qstr(item, "name"), s);
        }
        if (model.contains("electrical")) m.electrical = electricalFrom(model.at("electrical"));
        for (const json& j : model.value("properties", json::array())) {
            m.properties.push_back({qstr(j, "name"), qstr(j, "value")});
        }
        if (model.contains("appearance")) {
            const QColor color(QString::fromStdString(model.at("appearance").get<std::string>()));
            if (color.isValid()) {
                m.color = color;
            }
        }
        if (model.contains("configurations")) {
            m.configurations.clear();
            for (const auto& j : model.at("configurations")) {
                auto& row = m.configurations.emplace_back();
                row.name = qstr(j, "name");
                for (const auto& [key, value] : j.at("cells").items()) {
                    row.cells.insert(QString::fromStdString(key), QString::fromStdString(value.get<std::string>()));
                }
            }
            m.activeConfiguration = qstr(model, "activeConfiguration");
            if (!configuration(m, m.activeConfiguration)) {
                throw std::runtime_error("The active configuration is missing.");
            }
        }
        if (model.contains("equations")) {
            for (const json& j : model.at("equations")) {
                Equation eq;
                eq.target = QString::fromStdString(j.value("target", std::string()));
                eq.expression = QString::fromStdString(j.value("expression", std::string()));
                m.equations.push_back(eq);
            }
        }
        const json& c = model.at("counters");
        m.importCount = c.value("import", 0);
        for (const auto& j : model.value("external", json::array())) {
            auto& r = m.external.emplace_back();
            r.id = uuid(j, "id");
            r.feature = uuid(j, "feature");
            r.assembly = uuid(j, "assembly");
            r.owner = uuid(j, "owner");
            r.source = uuid(j, "source");
            r.sourceFile = uuid(j, "sourceFile");
            for (const auto& step : j.value("inside", json::array())) {
                r.inside.push_back({uuid(step, "component"), uuid(step, "file")});
            }
            if (j.contains("datum")) {
                r.datum = {uuid(j, "datum"), j.at("element").get<std::string>()};
                r.datumName = qstr(j, "datumName");
            }
            r.component = qstr(j, "component");
            r.frozen = j.value("frozen", false);
            if (j.value("boardFit", false)) {
                r.kind = ExternalReference::Kind::BoardFit;
            } else if (j.value("route", false)) {
                r.kind = ExternalReference::Kind::Route;
            } else if (j.contains("edges")) {
                r.kind = ExternalReference::Kind::Projection;
                r.edges = edgesFrom(j);
                r.curves = j.at("curves").get<std::vector<int>>();
                r.offset = j.value("offset", 0.);
                if (j.contains("loops")) {
                    r.face = faceRefFrom(j.at("loops"));
                }
            } else if (j.contains("face")) {
                r.face = faceRefFrom(j.at("face"));
                if (j.value("limit", false)) {
                    r.kind = ExternalReference::Kind::Limit;
                }
            } else {
                r.standard = j.value("standard", -1);
                r.plane = uuid(j, "plane");
            }
        }
        m.sketchCount = c.value("sketch", 0);
        m.extrudeCount = c.value("extrude", 0);
        m.cutCount = c.value("cut", 0);
        m.revolveCount = c.value("revolve", 0);
        m.revolveCutCount = c.value("revolveCut", 0);
        m.filletCount = c.value("fillet", 0);
        m.chamferCount = c.value("chamfer", 0);
        m.shellCount = c.value("shell", 0);
        m.draftCount = c.value("draft", 0);
        for (size_t i = 0; i < sheetKeys.size(); ++i) {
            m.sheetCounts[i] = c.value(sheetKeys[i], 0);
        }
        for (size_t i = 0; i < weldKeys.size(); ++i) {
            m.weldCounts[i] = c.value(weldKeys[i], 0);
        }
        for (size_t i = 0; i < plasticKeys.size(); ++i) {
            m.plasticCounts[i] = c.value(plasticKeys[i], 0);
        }
        m.ribCount = c.value("rib", 0);
        m.webCount = c.value("web", 0);
        m.domeCount = c.value("dome", 0);
        m.helixCount = c.value("helix", 0);
        m.spiralCount = c.value("spiral", 0);
        m.projectedCount = c.value("projectedCurve", 0);
        m.intersectionCount = c.value("intersectionCurve", 0);
        m.threadCount = c.value("thread", 0);
        m.embossCount = c.value("emboss", 0);
        m.engraveCount = c.value("engrave", 0);
        m.jointCount = c.value("joint", 0);
        m.dogboneCount = c.value("dogbone", 0);
        m.splitBodyCount = c.value("splitBody", 0);
        m.splitFaceCount = c.value("splitFace", 0);
        m.scaleCount = c.value("scale", 0);
        for (size_t i = 0; i < faceEditKeys.size(); ++i) {
            m.faceEditCounts[i] = c.value(faceEditKeys[i], 0);
        }
        m.planeCount = c.value("plane", 0);
        m.mirrorCount = c.value("mirror", 0);
        m.holeCount = c.value("hole", 0);
        m.sweepCount = c.value("sweep", 0);
        m.sweepCutCount = c.value("sweepCut", 0);
        for (size_t i = 0; i < surfaceNames.size(); ++i) {
            m.surfaceCounts[i] = c.value(surfaceKey(i) + "Surface", 0);
        }
        m.loftCount = c.value("loft", 0);
        m.loftCutCount = c.value("loftCut", 0);
        m.axisCount = c.value("axis", 0);
        m.pointCount = c.value("point", 0);
        m.combineCount = c.value("combine", 0);
        m.moveCount = c.value("move", 0);
        m.csysCount = c.value("csys", 0);
        m.connectionCount = c.value("connection", 0);
        m.clipCount = c.value("clip", 0);
        m.boardCount = c.value("board", 0);
        m.routeCount = c.value("route", 0);
        if (model.contains("routeDefaults")) {
            const auto& d = model.at("routeDefaults");
            auto defaults = std::make_shared<RouteDefaults>();
            defaults->project = QUuid(QString::fromStdString(d.at("project").get<std::string>()));
            defaults->snapshot = readCut(d.at("snapshot"));
            defaults->harness = readCut(d.at("harness"));
            m.routeDefaults = defaults;
        }
        m.openingsCount = c.value("openings", 0);
        for (size_t i = 0; i < primitiveNames.size(); ++i) {
            m.primitiveCounts[i] = c.value(primitiveKey(i), 0);
        }
        m.linearPatternCount = c.value("linearPattern", 0);
        m.curvePatternCount = c.value("curvePattern", 0);
        m.fillPatternCount = c.value("fillPattern", 0);
        m.circularPatternCount = c.value("circularPattern", 0);
        m.rollback = model.value("rollback", -1);

        for (const json& j : model.at("features")) {
            Feature f;
            f.id = uuid(j, "id");
            f.name = qstr(j, "name");
            f.suppressed = j.value("suppressed", false);
            f.body = uuid(j, "body");
            if (j.contains("boardFit")) f.boardFit = readBoardFit(j.at("boardFit"));
            const std::string type = j.at("type").get<std::string>();
            if (type == "import") {
                f.type = FeatureType::Import;
                f.import.shape = shapeFrom(entry(qstr(j, "shape")));
                f.import.sourceFile = qstr(j, "sourceFile");
                f.import.bodyName = qstr(j, "bodyName");
                if (f.import.shape.IsNull()) {
                    throw std::runtime_error("the shape of " + j.value("name", std::string()) + " is missing");
                }
            } else if (type == "openings") {
                f.type = FeatureType::Openings;
                f.plastic.face = faceRefFrom(j.at("wall"));
            } else if (type == "route") {
                f.type = FeatureType::Route;
                f.route = readRoute(j.at("graph"));
            } else if (type == "fitting") {
                f.type = FeatureType::Fitting;
                auto& p = f.fitting.emplace();
                p.kind = qstr(j, "kind");
                p.source = qstr(j, "source");
                p.rows = j.at("rows");
                p.count = j.at("count");
                p.angled = j.at("angled");
                for (const auto& [k, v] : j.at("sizes").items()) p.sizes[QString::fromStdString(k)] = v.get<double>();
            } else if (type == "board") {
                f.type = FeatureType::Board;
                auto board = std::make_shared<BoardShape>(j.at("snapshot").get<BoardShape>());
                if (j.contains("models")) {
                    for (const auto& [name, file] : j.at("models").items()) {
                        auto shape = shapeFrom(entry(QString::fromStdString(file.get<std::string>())));
                        if (shape.IsNull()) throw std::runtime_error("missing board model " + name);
                        board->models.emplace(name, shape);
                    }
                }
                f.board = std::move(board);
            } else if (type == "sketch") {
                f.type = FeatureType::Sketch;
            } else if (type == "extrude") {
                f.type = FeatureType::Extrude;
                ExtrudeParams& p = f.extrude;
                p.thin = readThin(j);
                p.sketch = uuid(j, "sketch");
                p.cut = j.value("cut", false);
                p.end = endFrom(j.value("end", std::string("blind")));
                p.depth = j.value("depth", 10.0);
                p.reverse = j.value("reverse", false);
                p.direction2 = j.value("direction2", false);
                p.depth2 = j.value("depth2", 10.0);
                p.merge = j.value("merge", true);
                p.upToPoint = pointRefFrom(j.value("upToPoint", json::object()));
                p.upToPlane = planeRefFrom(j.value("upToPlane", json::object()));
                if (j.contains("upToFace")) {
                    p.upToFace = faceRefFrom(j.at("upToFace"));
                } else if (j.contains("limitSurface")) {
                    const auto bytes = QByteArray::fromBase64(qstr(j, "limitSurface").toLatin1());
                    p.limitSurface = TopoDS::Face(shapeFrom(bytes));
                }
                p.draft = j.value("draft", 0.0);
                p.flipSide = p.cut && j.value("flipSide", false);
            } else if (type == "revolve") {
                f.type = FeatureType::Revolve;
                RevolveParams& p = f.revolve;
                p.thin = readThin(j);
                p.sketch = uuid(j, "sketch");
                p.cut = j.value("cut", false);
                p.axis = j.value("axis", sketch::Id{0});
                if (j.contains("axisRef")) {
                    p.axisRef = axisRefFrom(j["axisRef"]);
                }
                p.angle = j.value("angle", 360.0);
                p.reverse = j.value("reverse", false);
                p.midPlane = j.value("midPlane", false);
                p.direction2 = j.value("direction2", false);
                p.angle2 = j.value("angle2", 90.0);
                p.merge = j.value("merge", true);
            } else if (type == "fillet") {
                f.type = FeatureType::Fillet;
                f.fillet.radius = j.value("radius", 2.0);
                f.fillet.edges = edgesFrom(j);
                f.fillet.faces = facesFrom(j);
                f.fillet.features = idsFrom(j, "features");
                f.fillet.variable = j.contains("endRadius");
                f.fillet.endRadius = j.value("endRadius", f.fillet.endRadius);
                f.fillet.setback = j.contains("setback");
                f.fillet.setbackDistance = j.value("setback", f.fillet.setbackDistance);
                for (const auto& [key, set] : {std::pair{"faceSet1", &f.fillet.faceSet1}, std::pair{"faceSet2", &f.fillet.faceSet2}}) {
                    if (j.contains(key)) {
                        for (const json& r : j.at(key)) {
                            set->push_back(faceRefFrom(r));
                        }
                    }
                }
            } else if (type == "chamfer") {
                f.type = FeatureType::Chamfer;
                ChamferParams& p = f.chamfer;
                const std::string kind = j.value("chamferType", std::string("distance"));
                p.type = kind == "twoDistances"    ? ChamferType::TwoDistances
                         : kind == "angleDistance" ? ChamferType::AngleDistance
                                                   : ChamferType::Distance;
                p.distance = j.value("distance", 1.0);
                p.distance2 = j.value("distance2", 1.0);
                p.angle = j.value("angle", 45.0);
                p.flip = j.value("flip", false);
                p.edges = edgesFrom(j);
                p.faces = facesFrom(j);
                p.features = idsFrom(j, "features");
            } else if (type == "face-edit") {
                const auto kind = j.value("kind", std::string());
                const auto it = std::find(faceEditKeys.begin(), faceEditKeys.end(), kind);
                if (it == faceEditKeys.end()) {
                    f.type = FeatureType::Unknown;
                    f.unknown.type = type;
                    f.unknown.data = j.dump();
                } else {
                    f.type = FeatureType::FaceEdit;
                    auto& p = f.faceEdit;
                    p.kind = static_cast<FaceEditKind>(it - faceEditKeys.begin());
                    p.faces = facesFrom(j);
                    p.distance = j.value("distance", 1.0);
                    p.dx = j.value("dx", 0.0);
                    p.dy = j.value("dy", 0.0);
                    p.dz = j.value("dz", 0.0);
                    p.angle = j.value("angle", 0.0);
                    p.axis = axisRefFrom(j.at("axis"));
                    p.plane = planeRefFrom(j.at("plane"));
                    p.surface = uuid(j, "surface");
                    p.heal = j.value("heal", true);
                    p.tangent = j.value("tangent", false); // files from before it: the face alone
                }
            } else if (type == "shell") {
                f.type = FeatureType::Shell;
                ShellParams& p = f.shell;
                p.thickness = j.value("thickness", 2.0);
                p.outward = j.value("outward", false);
                if (j.contains("faces")) {
                    for (const json& r : j.at("faces")) {
                        p.faces.push_back(faceRefFrom(r));
                    }
                }
            } else if (type == "rib") {
                f.type = FeatureType::Rib;
                auto& p = f.rib;
                p.web = j.value("web", false);
                p.sketch = uuid(j, "sketch");
                p.thickness = j.at("thickness").get<double>();
                p.draft = j.value("draft", 0.0);
                p.normal = j.value("normal", false);
                p.reverse = j.value("reverse", false);
                const auto side = j.value("side", "both");
                p.side = side == "first" ? kernel::RibSide::First
                         : side == "second" ? kernel::RibSide::Second : kernel::RibSide::Both;
            } else if (type == "emboss") {
                f.type = FeatureType::Emboss;
                EmbossParams& p = f.emboss;
                p.sketch = uuid(j, "sketch");
                if (j.contains("face")) {
                    p.face = faceRefFrom(j.at("face"));
                }
                p.engrave = j.value("engrave", false);
                p.height = j.value("height", p.height);
            } else if (type == "thread") {
                f.type = FeatureType::Thread;
                ThreadParams& p = f.thread;
                if (j.contains("face")) {
                    p.face = faceRefFrom(j.at("face"));
                }
                p.flip = j.value("flip", false);
                const std::string family = j.value("family", "metric");
                p.family = family == "metricFine" ? ThreadFamily::MetricFine
                           : family == "unc"      ? ThreadFamily::UnifiedCoarse
                           : family == "unf"      ? ThreadFamily::UnifiedFine
                           : family == "pipe"     ? ThreadFamily::Pipe
                                                  : ThreadFamily::MetricCoarse;
                p.size = QString::fromStdString(j.value("size", std::string()));
                p.major = j.value("major", p.major);
                p.pitch = j.value("pitch", p.pitch);
                p.fullLength = j.value("fullLength", true);
                p.length = j.value("length", p.length);
                p.offset = j.value("offset", 0.0);
                p.clearance = j.value("clearance", 0.0);
                p.leftHand = j.value("leftHand", false);
            } else if (type == "curve") {
                f.type = FeatureType::Curve;
                CurveParams& p = f.curve;
                const std::string kind = j.value("kind", "helix");
                p.kind = kind == "spiral"       ? CurveKind::Spiral
                         : kind == "projected"    ? CurveKind::Projected
                         : kind == "intersection" ? CurveKind::Intersection
                                                  : CurveKind::Helix;
                p.sketch = uuid(j, "sketch");
                const std::string by = j.value("by", "pitchAndTurns");
                p.by = by == "heightAndTurns" ? HelixBy::HeightAndTurns
                       : by == "heightAndPitch" ? HelixBy::HeightAndPitch
                                                : HelixBy::PitchAndTurns;
                p.pitch = j.value("pitch", p.pitch);
                p.turns = j.value("turns", p.turns);
                p.height = j.value("height", p.height);
                p.taper = j.value("taper", 0.0);
                p.startAngle = j.value("startAngle", 0.0);
                p.clockwise = j.value("clockwise", false);
                p.reverse = j.value("reverse", false);
                for (const auto& ref : j.value("faces", json::array())) {
                    p.faces.push_back(faceRefFrom(ref));
                }
                for (const auto& ref : j.value("others", json::array())) {
                    p.others.push_back(faceRefFrom(ref));
                }
                if (j.contains("plane")) {
                    p.plane = planeRefFrom(j.at("plane"));
                }
            } else if (type == "joint") {
                f.type = FeatureType::Joint;
                JointParams& p = f.joint;
                p.first = uuid(j, "first");
                p.second = uuid(j, "second");
                p.fingers = j.value("fingers", 5);
                p.clearance = j.value("clearance", 0.0);
                p.flip = j.value("flip", false);
            } else if (type == "dogbone") {
                f.type = FeatureType::Dogbone;
                f.dogbone.toolDiameter = j.at("toolDiameter").get<double>();
                for (const auto& ref : j.at("faces")) {
                    f.dogbone.faces.push_back(faceRefFrom(ref));
                }
            } else if (type == "dome") {
                f.type = FeatureType::Dome;
                f.dome.height = j.at("height").get<double>();
                f.dome.continuous = j.value("continuous", false);
                for (const auto& ref : j.at("faces")) {
                    f.dome.faces.push_back(faceRefFrom(ref));
                }
            } else if (type == "sheet-metal") {
                const auto kind = j.at("kind").get<std::string>();
                const auto it = std::find(sheetKeys.begin(), sheetKeys.end(), kind);
                if (it == sheetKeys.end()) {
                    f.type = FeatureType::Unknown;
                    f.unknown.type = kind;
                    f.unknown.data = j.dump();
                } else {
                    f.type = FeatureType::SheetMetal;
                    auto& p = f.sheet;
                    p.kind = static_cast<SheetKind>(it - sheetKeys.begin());
                    p.sketch = uuid(j, "sketch");
                    p.edges = edgesFrom(j);
                    if (j.contains("fixed")) {
                        p.fixed = faceRefFrom(j.at("fixed"));
                    }
                    for (const auto& face : j.value("unfold", json::array())) {
                        p.bends.push_back(faceRefFrom(face));
                    }
                    p.grain = j.value("grain", 0.0);
                    if (p.kind == SheetKind::Base || p.kind == SheetKind::Convert) {
                        p.rules = rulesFrom(j.at("rules"));
                    }
                    p.position = static_cast<kernel::FlangePosition>(j.value("position", 2));
                    p.hem = static_cast<kernel::HemType>(j.value("hem", 1));
                    p.corner = static_cast<kernel::CornerType>(j.value("corner", 0));
                    p.depth = j.at("depth");
                    p.length = j.at("length");
                    p.angle = j.at("angle");
                    p.height = j.at("height");
                    p.radius = j.at("radius");
                    p.start = j.at("start");
                    p.end = j.at("end");
                    p.gap = j.at("gap");
                    p.reverse = j.value("reverse", false);
                    p.fixedOther = j.value("fixedOther", false);
                    p.centred = j.value("centred", false);
                }
            } else if (type == "weld") {
                const auto kind = j.at("kind").get<std::string>();
                const auto it = std::find(weldKeys.begin(), weldKeys.end(), kind);
                if (it == weldKeys.end()) {
                    f.type = FeatureType::Unknown;
                    f.unknown.type = type;
                    f.unknown.data = j.dump();
                } else {
                    f.type = FeatureType::Weld;
                    auto& p = f.weld;
                    p.kind = static_cast<WeldKind>(it - weldKeys.begin());
                    p.paths = idsFrom(j, "paths");
                    const auto& s = j.at("section");
                    p.section = {s.at("name").get<std::string>(), s.at("shape").get<std::string>(),
                                 s.value("width", 0.), s.value("height", 0.), s.value("wall", 0.),
                                 s.value("flange", 0.), s.value("sketch", std::string()),
                                 s.value("corner", 0.), s.value("root", 0.), s.value("toe", 0.)};
                    const auto joint = j.value("joint", std::string());
                    p.joint = joint == "first" ? kernel::JointStyle::First
                            : joint == "second" ? kernel::JointStyle::Second
                            : joint == "separate" ? kernel::JointStyle::Separate : kernel::JointStyle::Mitre;
                    p.member = uuid(j, "member");
                    p.other = uuid(j, "other");
                    p.start = j.value("start", false);
                    if (j.contains("face")) {
                        p.face = faceRefFrom(j.at("face"));
                    }
                    p.angle = j.value("angle", p.angle);
                    p.x = j.value("x", p.x);
                    p.y = j.value("y", p.y);
                    p.gap = j.value("gap", p.gap);
                    p.thickness = j.value("thickness", p.thickness);
                    p.inset = j.value("inset", p.inset);
                    p.chamfer = j.value("chamfer", p.chamfer);
                    p.size = j.value("size", p.size);
                    p.position = j.value("position", p.position);
                }
            } else if (type == "plastic") {
                const auto kind = j.at("kind").get<std::string>();
                const auto it = std::find(plasticKeys.begin(), plasticKeys.end(), kind);
                if (it == plasticKeys.end()) {
                    f.type = FeatureType::Unknown;
                    f.unknown.type = kind;
                    f.unknown.data = j.dump();
                } else {
                    f.type = FeatureType::Plastic;
                    auto& p = f.plastic;
                    p.kind = static_cast<PlasticKind>(it - plasticKeys.begin());
                    if (j.contains("face")) {
                        p.face = faceRefFrom(j.at("face"));
                    }
                    p.edges = edgesFrom(j);
                    p.sketch = uuid(j, "sketch");
                    p.target = uuid(j, "target");
                    p.hook = uuid(j, "hook");
                    j.at("positions").get_to(p.positions);
                    const auto mode = j.at("mode").get<int>();
                    if (mode < 0 || mode > 2) {
                        throw std::runtime_error("Unknown lip and groove mode.");
                    }
                    p.mode = static_cast<kernel::LipMode>(mode);
                    p.size = qstr(j, "size");
                    p.width = j.value("width", p.width);
                    p.height = j.value("height", p.height);
                    p.clearance = j.value("clearance", p.clearance);
                    p.length = j.value("length", p.length);
                    p.root = j.value("root", p.root);
                    p.tip = j.value("tip", p.tip);
                    p.catchDepth = j.value("catchDepth", p.catchDepth);
                    p.catchAngle = j.value("catchAngle", p.catchAngle);
                    p.direction = j.value("direction", p.direction);
                    p.diameter = j.value("diameter", p.diameter);
                    p.draft = j.value("draft", p.draft);
                    p.fillet = j.value("fillet", p.fillet);
                    p.pinHeight = j.value("pinHeight", p.pinHeight);
                    p.ribs = j.value("ribs", p.ribs);
                    p.ribThickness = j.value("ribThickness", p.ribThickness);
                    p.ribHeight = j.value("ribHeight", p.ribHeight);
                    p.ribLength = j.value("ribLength", p.ribLength);
                    p.outside = j.value("outside", p.outside);
                    p.toWalls = j.value("toWalls", p.toWalls);
                    p.pin = j.value("pin", p.pin);
                }
            } else if (type == "primitive") {
                const std::string kind = j.at("kind").get<std::string>();
                size_t index = 0;
                while (index < primitiveNames.size() && primitiveKey(index) != kind) {
                    ++index;
                }
                if (index == primitiveNames.size()) {
                    f.type = FeatureType::Unknown;
                    f.unknown.type = kind;
                    f.unknown.data = j.dump();
                } else {
                    f.type = FeatureType::Primitive;
                    PrimitiveParams& p = f.primitive;
                    p.kind = static_cast<PrimitiveKind>(index);
                    p.plane = planeRefFrom(j.at("plane"));
                    p.x = j.value("x", 0.0);
                    p.y = j.value("y", 0.0);
                    p.angle = j.value("angle", 0.0);
                    p.reverse = j.value("reverse", false);
                    p.cut = j.value("cut", false);
                    p.merge = j.value("merge", true);
                    for (const auto& dim : kernel::primitiveDimensions(p.kind)) {
                        p.*dim.value = j.at("sizes").at(dim.name).get<double>();
                    }
                    p.leftHand = j.value("leftHand", false);
                    p.path = uuid(j, "path");
                    p.edges = edgesFrom(j);
                    p.followPath = j.value("followPath", true);
                }
            } else if (type == "surface") {
                f.type = FeatureType::Surface;
                auto& p = f.surface;
                const auto kind = j.at("kind").get<std::string>();
                size_t index = 0;
                while (index < surfaceNames.size() && surfaceKey(index) != kind) {
                    ++index;
                }
                if (index == surfaceNames.size()) {
                    f.type = FeatureType::Unknown;
                    f.unknown.type = kind;
                    f.unknown.data = j.dump();
                    m.features.push_back(std::move(f));
                    continue;
                }
                p.kind = static_cast<SurfaceKind>(index);
                p.sketches = idsFrom(j, "sketches");
                p.rails = idsFrom(j, "rails");
                p.edges = edgesFrom(j);
                p.faces = facesFrom(j);
                if (j.contains("axis")) {
                    p.axis = axisRefFrom(j.at("axis"));
                }
                p.line = j.value("line", 0);
                p.length = j.value("length", 10.0);
                p.back = j.value("back", 0.0);
                p.angle = j.value("angle", 360.0);
                p.reverse = j.value("reverse", false);
                p.keepNormal = j.value("keepNormal", false);
                p.ruled = j.value("ruled", false);
                const auto ruling = j.value("ruling", "direction");
                p.ruling = ruling == "normal" ? Ruling::Normal : ruling == "tangent" ? Ruling::Tangent : Ruling::Direction;
                for (const auto& point : j.value("points", json::array())) {
                    auto& at = p.points.emplace_back();
                    if (point.is_array()) {
                        at.x = point.at(0);
                        at.y = point.at(1);
                        at.z = point.at(2);
                    } else {
                        at.kind = PointKind::Reference;
                        at.ref = pointRefFrom(point);
                    }
                }
                p.bodies = idsFrom(j, "bodies");
                p.tolerance = j.value("tolerance", 0.001);
                p.solid = j.value("solid", false);
                p.plane = planeRefFrom(j.value("plane", json::object()));
                p.cutter = uuid(j, "cutter");
                p.pieces = j.value("pieces", std::vector<int>{1});
                p.marks = marksFrom(j);
                p.remove = j.value("remove", false);
                p.holesOnly = j.value("holesOnly", false);
                const std::string ends = j.value("ends", "");
                p.ends = ends == "same" ? RailEnds::Same : ends == "opposite" ? RailEnds::Opposite : RailEnds::Nearest;
                p.linear = j.value("linear", false);
                p.both = j.value("both", false);
                p.merge = j.value("merge", false);
                p.cut = j.value("cut", false);
            } else if (type == "sweep") {
                f.type = FeatureType::Sweep;
                f.sweep.profile = uuid(j, "profile");
                f.sweep.path = uuid(j, "path");
                f.sweep.keepNormal = j.value("keepNormal", false);
                f.sweep.cut = j.value("cut", false);
                f.sweep.merge = j.value("merge", true);
            } else if (type == "loft") {
                f.type = FeatureType::Loft;
                f.loft.profiles = idsFrom(j, "profiles");
                f.loft.rails = idsFrom(j, "rails");
                f.loft.ruled = j.value("ruled", false);
                f.loft.cut = j.value("cut", false);
                f.loft.merge = j.value("merge", true);
            } else if (type == "hole") {
                f.type = FeatureType::Hole;
                HoleParams& p = f.hole;
                p.sketch = uuid(j, "sketch");
                const std::string kind = j.value("kind", std::string("simple"));
                p.type = kind == "counterbore"   ? HoleType::Counterbore
                         : kind == "countersink" ? HoleType::Countersink
                         : kind == "tapped"      ? HoleType::Tapped
                                                 : HoleType::Simple;
                p.standard = j.value("standard", std::string("metric")) == "inch" ? HoleStandard::Inch
                                                                                 : HoleStandard::Metric;
                p.diameter = j.value("diameter", 6.6);
                p.throughAll = j.value("throughAll", true);
                p.depth = j.value("depth", 10.0);
                p.tipAngle = j.value("tipAngle", 118.0);
                p.counterboreDiameter = j.value("counterboreDiameter", 11.0);
                p.counterboreDepth = j.value("counterboreDepth", 6.4);
                p.countersinkDiameter = j.value("countersinkDiameter", 13.7);
                p.countersinkAngle = j.value("countersinkAngle", 90.0);
                p.reverse = j.value("reverse", false);
                if (p.type == HoleType::Tapped) {
                    p.thread = QString::fromStdString(j.value("thread", std::string()));
                    p.threadDiameter = j.value("threadDiameter", 6.0);
                    p.threadPitch = j.value("threadPitch", 1.0);
                    p.threadThrough = j.value("threadThrough", false);
                    p.threadDepth = j.value("threadDepth", 12.0);
                }
            } else if (type == "pattern") {
                f.type = FeatureType::Pattern;
                PatternParams& p = f.pattern;
                const auto kind = j.value("kind", "linear");
                if (kind == "curve") {
                    p.type = PatternType::Curve;
                    p.sketch = uuid(j, "sketch");
                    p.edges = edgesFrom(j);
                    p.equal = j.value("equal", true);
                    p.turn = j.value("turn", false);
                } else if (kind == "fill") {
                    p.type = PatternType::Fill;
                    p.sketch = uuid(j, "sketch");
                    if (j.contains("face")) {
                        p.face = faceRefFrom(j.at("face"));
                    }
                    const auto layout = j.value("layout", "square");
                    p.layout = layout == "rings" ? FillLayout::Rings
                               : layout == "staggered" ? FillLayout::Staggered : FillLayout::Square;
                    p.margin = j.value("margin", 0.0);
                    p.limitFill = j.value("limitFill", false);
                } else {
                    p.type = kind == "circular" ? PatternType::Circular : PatternType::Linear;
                }
                p.features = idsFrom(j, "features");
                p.bodies = idsFrom(j, "bodies");
                if (j.contains("direction")) {
                    p.direction = axisRefFrom(j.at("direction"));
                }
                p.reverse = j.value("reverse", false);
                p.spacing = j.value("spacing", 10.0);
                p.angle = j.value("angle", 360.0);
                p.count = j.value("count", 3);
                p.useDirection2 = j.value("useDirection2", false);
                if (j.contains("direction2")) {
                    p.direction2 = axisRefFrom(j.at("direction2"));
                }
                p.reverse2 = j.value("reverse2", false);
                p.spacing2 = j.value("spacing2", 10.0);
                p.count2 = j.value("count2", 2);
                p.merge = j.value("merge", true);
                p.skip = j.value("skip", std::vector<int>{});
            } else if (type == "mirror") {
                f.type = FeatureType::Mirror;
                f.mirror.plane = planeRefFrom(j.at("plane"));
                if (j.contains("bodies")) {
                    for (const json& b : j.at("bodies")) {
                        f.mirror.bodies.push_back(QUuid::fromString(QString::fromStdString(b.get<std::string>())));
                    }
                }
                f.mirror.merge = j.value("merge", true);
                f.mirror.features = idsFrom(j, "features");
                f.mirror.faces = facesFrom(j);
            } else if (type == "plane") {
                f.type = FeatureType::Plane;
                PlaneParams& p = f.plane;
                const std::string kind = j.value("kind", std::string("offset"));
                p.kind = kind == "angle"             ? PlaneKind::Angle
                         : kind == "threePoints"     ? PlaneKind::ThreePoints
                         : kind == "parallelAtPoint" ? PlaneKind::ParallelAtPoint
                         : kind == "normalToCurve"   ? PlaneKind::NormalToCurve
                         : kind == "midPlane"        ? PlaneKind::MidPlane
                                                     : PlaneKind::Offset;
                p.base = planeRefFrom(j.at("base"));
                p.distance = j.value("distance", 10.0);
                p.flip = j.value("flip", false);
                p.axis = axisRefFrom(j.value("axis", json::object()));
                p.angle = j.value("angle", 45.0);
                p.point1 = pointRefFrom(j.value("point1", json::object()));
                p.point2 = pointRefFrom(j.value("point2", json::object()));
                p.point3 = pointRefFrom(j.value("point3", json::object()));
                p.plane2 = planeRefFrom(j.value("plane2", json::object()));
            } else if (type == "axis") {
                f.type = FeatureType::Axis;
                AxisParams& p = f.axis;
                const std::string kind = j.value("kind", std::string("reference"));
                p.kind = kind == "twoPlanes" ? AxisKind::TwoPlanes : kind == "twoPoints" ? AxisKind::TwoPoints : AxisKind::Reference;
                p.ref = axisRefFrom(j.value("ref", json::object()));
                p.plane1 = planeRefFrom(j.value("plane1", json::object()));
                p.plane2 = planeRefFrom(j.value("plane2", json{{"standard", 1}}));
                p.point1 = pointRefFrom(j.value("point1", json::object()));
                p.point2 = pointRefFrom(j.value("point2", json::object()));
            } else if (type == "combine") {
                f.type = FeatureType::Combine;
                CombineParams& p = f.combine;
                const std::string op = j.value("op", std::string("add"));
                p.op = op == "subtract" ? CombineOp::Subtract : op == "common" ? CombineOp::Common : CombineOp::Add;
                p.target = uuid(j, "target");
                p.tools = idsFrom(j, "tools");
                p.keepTools = j.value("keepTools", false);
            } else if (type == "splitBody" || type == "splitFace") {
                f.type = type == "splitBody" ? FeatureType::SplitBody : FeatureType::SplitFace;
                auto& p = f.split;
                p.plane = planeRefFrom(j.at("plane"));
                p.sketch = uuid(j, "sketch");
                p.bodies = idsFrom(j, "bodies");
                p.keep = j.value("keep", std::vector<int>{});
                p.marks = marksFrom(j);
                for (const auto& face : j.at("faces")) {
                    p.faces.push_back(faceRefFrom(face));
                }
            } else if (type == "scale") {
                f.type = FeatureType::Scale;
                auto& p = f.scale;
                p.bodies = idsFrom(j, "bodies");
                p.aboutMass = j.value("aboutMass", false);
                p.point.ref = pointRefFrom(j.at("origin"));
                p.point.kind = j.value("coordinates", false) ? PointKind::Coordinates : PointKind::Reference;
                const auto& point = j.at("point");
                p.point.x = point.at(0);
                p.point.y = point.at(1);
                p.point.z = point.at(2);
                p.uniform = j.value("uniform", true);
                const auto& factors = j.at("factors");
                p.x = factors.at(0);
                p.y = factors.at(1);
                p.z = factors.at(2);
            } else if (type == "move") {
                f.type = FeatureType::Move;
                MoveParams& p = f.move;
                p.bodies = idsFrom(j, "bodies");
                const json t = j.value("translate", json::array({0.0, 0.0, 0.0}));
                p.dx = t.at(0).get<double>();
                p.dy = t.at(1).get<double>();
                p.dz = t.at(2).get<double>();
                p.axis = axisRefFrom(j.value("axis", json{{"standard", 2}}));
                p.angle = j.value("angle", 0.0);
                p.copy = j.value("copy", false);
            } else if (type == "csys") {
                f.type = FeatureType::Csys;
                CsysParams& p = f.csys;
                p.origin = pointRefFrom(j.value("origin", json::object()));
                p.xAxis = axisRefFrom(j.value("x", json{{"standard", 0}}));
                p.zAxis = axisRefFrom(j.value("z", json{{"standard", 2}}));
                p.flipX = j.value("flipX", false);
                p.flipZ = j.value("flipZ", false);
            } else if (type == "point") {
                f.type = FeatureType::Point;
                f.point = placeFrom(j);
            } else if (type == "connection") {
                f.type = FeatureType::Connection;
                f.connection = connectionFrom(j);
            } else if (type == "draft") {
                f.type = FeatureType::Draft;
                DraftParams& p = f.draft;
                p.angle = j.value("angle", 3.0);
                p.reverse = j.value("reverse", false);
                if (j.contains("neutral")) {
                    p.neutral = faceRefFrom(j.at("neutral"));
                }
                if (j.contains("faces")) {
                    for (const json& r : j.at("faces")) {
                        p.faces.push_back(faceRefFrom(r));
                    }
                }
            } else {
                // From an add-on that is not installed, or a newer version: kept, not built.
                f.type = FeatureType::Unknown;
                f.unknown.type = type;
                f.unknown.addon = qstr(j, "addon");
                f.unknown.data = j.dump();
            }
            m.features.push_back(std::move(f));
        }
        for (const json& j : model.at("sketches")) {
            SketchFeature s;
            s.id = uuid(j, "id");
            s.name = qstr(j, "name");
            s.planeName = qstr(j, "planeName");
            const json& pl = j.at("plane");
            s.plane = gp_Ax3(gp_Pnt(toXyz(pl.at("origin"))), gp_Dir(toXyz(pl.at("normal"))), gp_Dir(toXyz(pl.at("x"))));
            if (j.contains("face")) {
                s.face = faceRefFrom(j.at("face"));
            }
            s.onPlane = uuid(j, "onPlane");
            s.visible = j.value("visible", true);
            s.status = statusFrom(j.value("status", std::string("under")));
            std::string error;
            if (!sketch::Sketch::fromJson(j.at("sketch"), s.sketch, &error)) {
                spdlog::warn("sketch {}: {}", str(s.name), error);
                throw std::runtime_error(str(s.name) + ": " + readProblem(error).toStdString());
            }
            m.sketches.push_back(std::move(s));
        }
        const auto bodyFrom = [](const json& j) {
            Body b;
            b.id = uuid(j, "id");
            b.name = qstr(j, "name");
            b.visible = j.value("visible", true);
            if (j.contains("color")) {
                b.color = QColor(qstr(j, "color"));
            }
            for (const json& f : j.value("faceColors", json::array())) {
                const QColor color(qstr(f, "color"));
                if (f.contains("face") && color.isValid()) {
                    b.faceColors.emplace_back(faceRefFrom(f.at("face")), color);
                }
            }
            return b;
        };
        for (const json& j : model.at("bodies")) {
            m.bodies.push_back(bodyFrom(j)); // names and colours; the rebuild adds the shapes
        }
        for (const json& j : model.value("awayBodies", json::array())) {
            m.awayBodies.push_back(bodyFrom(j));
            m.awayBodies.back().feature = uuid(j, "feature");
        }
        if (model.contains("addons")) {
            m.addonData = model.at("addons").dump();
        }
        for (const auto& [name, bytes] : archive) {
            if (name.startsWith(QLatin1String("addons/"))) {
                m.addonFiles.emplace_back(name, bytes);
            }
        }
        unpackBuild(m, entry(QString::fromLatin1(kBuiltEntry)), entry(QStringLiteral("model.json")));
        loadPoints(m, path);
        out.ok = true;
    } catch (const std::exception& e) {
        spdlog::warn("cannot read part {}: {}", path.toStdString(), e.what());
        out.error = QObject::tr("%1 could not be read: %2").arg(QFileInfo(path).fileName(), readProblem(e));
        out.model = {};
    }
    return out;
}

} // namespace

} // namespace bl::doc
