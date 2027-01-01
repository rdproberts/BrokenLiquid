#include "drawing/DrawingFile.h"
#include "drawing/HarnessView.h"
#include "drawing/HarnessArrange.h"

#include "bl/Version.h"
#include "doc/Archive.h"
#include "doc/JsonRefs.h"
#include "doc/StoredBuild.h"
#include "drawing/Annotations.h"
#include "drawing/DrawingRebuild.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QObject>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace bl::drawing {
namespace {

using nlohmann::json;

std::string str(const QString& s) { return s.toStdString(); }
QString qstr(const json& j, const char* key) {
    return j.contains(key) && j.at(key).is_string() ? QString::fromStdString(j.at(key).get<std::string>()) : QString();
}
std::string idOf(const QUuid& id) { return id.toString(QUuid::WithoutBraces).toStdString(); }
QUuid uuid(const json& j, const char* key) { return QUuid::fromString(qstr(j, key)); }
QUuid uuidOrNew(const json& j, const char* key) {
    const QUuid id = uuid(j, key);
    return id.isNull() ? QUuid::createUuid() : id;
}

template <typename E>
using Names = std::pair<E, const char*>;

constexpr Names<ViewKind> kViewKinds[] = {{ViewKind::Model, "model"},
                                          {ViewKind::Projected, "projected"},
                                          {ViewKind::Section, "section"},
                                          {ViewKind::Detail, "detail"},
                                          {ViewKind::Harness, "harness"}};
constexpr Names<Side> kSides[] = {{Side::Left, "left"}, {Side::Right, "right"}, {Side::Above, "above"}, {Side::Below, "below"}};
constexpr Names<Orientation> kOrientationNames[] = {
    {Orientation::Front, "front"}, {Orientation::Back, "back"}, {Orientation::Left, "left"},
    {Orientation::Right, "right"}, {Orientation::Top, "top"},   {Orientation::Bottom, "bottom"},
    {Orientation::Isometric, "isometric"}};
constexpr Names<Paper> kPapers[] = {{Paper::A4, "A4"},        {Paper::A3, "A3"},        {Paper::A2, "A2"},
                                    {Paper::A1, "A1"},        {Paper::A0, "A0"},        {Paper::AnsiA, "ANSI A"},
                                    {Paper::AnsiB, "ANSI B"}, {Paper::AnsiC, "ANSI C"}, {Paper::AnsiD, "ANSI D"},
                                    {Paper::AnsiE, "ANSI E"}};
constexpr Names<AnnotationType> kAnnotationTypes[] = {
    {AnnotationType::Dimension, "dimension"},     {AnnotationType::CentreMark, "centreMark"},
    {AnnotationType::Centreline, "centreline"},   {AnnotationType::Note, "note"},
    {AnnotationType::HoleCallout, "holeCallout"}, {AnnotationType::Balloon, "balloon"},
    {AnnotationType::Table, "table"},             {AnnotationType::Sketch, "sketch"}};
constexpr Names<SketchStyle> kSketchStyles[] = {{SketchStyle::Thick, "thick"},
                                                                 {SketchStyle::Thin, "thin"},
                                                                 {SketchStyle::Dashed, "dashed"},
                                                                 {SketchStyle::Centre, "centre"}};
constexpr Names<DimensionType> kDimensionTypes[] = {
    {DimensionType::Horizontal, "horizontal"}, {DimensionType::Vertical, "vertical"}, {DimensionType::Aligned, "aligned"},
    {DimensionType::Angle, "angle"},           {DimensionType::Radius, "radius"},     {DimensionType::Diameter, "diameter"},
    {DimensionType::OrdinateX, "ordinateX"},   {DimensionType::OrdinateY, "ordinateY"},
    {DimensionType::Chamfer, "chamfer"}};
constexpr Names<Tolerance::Kind> kTolerances[] = {{Tolerance::Kind::None, "none"},
                                                  {Tolerance::Kind::Symmetric, "symmetric"},
                                                  {Tolerance::Kind::Deviation, "deviation"},
                                                  {Tolerance::Kind::Limits, "limits"},
                                                  {Tolerance::Kind::Reference, "reference"}};
constexpr Names<Anchor::Kind> kAnchorKinds[] = {{Anchor::Kind::None, "none"},
                                                {Anchor::Kind::Edge, "edge"},
                                                {Anchor::Kind::Face, "face"},
                                                {Anchor::Kind::SketchPoint, "sketchPoint"},
                                                {Anchor::Kind::SketchCurve, "sketchCurve"},
                                                {Anchor::Kind::Harness, "harness"}};
constexpr Names<Anchor::At> kPlaces[] = {{Anchor::At::Whole, "whole"},
                                         {Anchor::At::Start, "start"},
                                         {Anchor::At::End, "end"},
                                         {Anchor::At::Middle, "middle"},
                                         {Anchor::At::Centre, "centre"}};
constexpr Names<TextAlign> kAligns[] = {{TextAlign::Left, "left"}, {TextAlign::Centre, "centre"}, {TextAlign::Right, "right"}};

template <typename E, size_t N>
const char* nameIn(const Names<E> (&table)[N], E value) {
    for (const auto& [v, name] : table) {
        if (v == value) {
            return name;
        }
    }
    return table[0].second;
}
// The value `key` names; `missing` without the key. Throws for names from a newer version.
template <typename E, size_t N>
E valueOf(const json& j, const char* key, const Names<E> (&table)[N], E missing) {
    if (!j.contains(key)) {
        return missing;
    }
    const std::string name = j.at(key).get<std::string>();
    for (const auto& [v, n] : table) {
        if (name == n) {
            return v;
        }
    }
    throw std::runtime_error("unknown " + std::string(key) + " " + name);
}

json pointJson(P2 p) { return json::array({p.x, p.y}); }
P2 pointFrom(const json& j) { return {j.at(0).get<double>(), j.at(1).get<double>()}; }
P2 pointFrom(const json& j, const char* key) { return j.contains(key) ? pointFrom(j.at(key)) : P2{}; }
json boxJson(const Box2& b) { return b.isEmpty() ? json(nullptr) : json::array({b.x0, b.y0, b.x1, b.y1}); }
Box2 boxFrom(const json& j) {
    Box2 b;
    if (j.is_array()) {
        b.x0 = j.at(0).get<double>(), b.y0 = j.at(1).get<double>();
        b.x1 = j.at(2).get<double>(), b.y1 = j.at(3).get<double>();
    }
    return b;
}

json flat(const std::vector<P2>& points) {
    json out = json::array();
    for (const P2 p : points) {
        out.push_back(p.x);
        out.push_back(p.y);
    }
    return out;
}
std::vector<P2> pointsFrom(const json& j) {
    std::vector<P2> points(j.size() / 2);
    for (size_t i = 0; i < points.size(); ++i) {
        points[i] = {j.at(2 * i).get<double>(), j.at(2 * i + 1).get<double>()};
    }
    return points;
}
// Curves as bare numbers (there are thousands): 4 a line, 5 an arc, more a polyline.
json curveJson(const Curve2& c) {
    switch (c.type) {
    case Curve2::Type::Line: return json::array({c.a.x, c.a.y, c.b.x, c.b.y});
    case Curve2::Type::Arc: return json::array({c.center.x, c.center.y, c.radius, c.start, c.sweep});
    case Curve2::Type::Polyline: break;
    }
    return flat(c.points);
}
Curve2 curveFrom(const json& j) {
    if (j.size() == 5) {
        return Curve2::arc(pointFrom(j), j.at(2).get<double>(), j.at(3).get<double>(), j.at(4).get<double>());
    }
    const std::vector<P2> points = pointsFrom(j);
    if (points.size() < 2) {
        throw std::runtime_error("a curve without points");
    }
    return points.size() == 2 ? Curve2::line(points[0], points[1]) : Curve2::polyline(points);
}

json anchorJson(const Anchor& a) {
    json j{{"kind", nameIn(kAnchorKinds, a.kind)}};
    switch (a.kind) {
    case Anchor::Kind::None: break;
    case Anchor::Kind::Edge:
        j["edge"] = doc::edgeRefJson(a.edge);
        if (a.at != Anchor::At::Whole) {
            j["at"] = nameIn(kPlaces, a.at);
        }
        if (a.at == Anchor::At::Start || a.at == Anchor::At::End) {
            j["hint"] = a.hint;
        }
        break;
    case Anchor::Kind::Harness:
        j["line"] = a.harnessLine;
        j["at"] = nameIn(kPlaces, a.at);
        break;
    case Anchor::Kind::Face: j["face"] = doc::faceRefJson(a.face); break;
    case Anchor::Kind::SketchPoint:
    case Anchor::Kind::SketchCurve:
        j["sketch"] = idOf(a.sketch);
        j["entity"] = a.entity;
        break;
    }
    return j;
}
Anchor anchorFrom(const json& j) {
    Anchor a;
    a.kind = valueOf(j, "kind", kAnchorKinds, Anchor::Kind::None);
    a.at = valueOf(j, "at", kPlaces, Anchor::At::Whole);
    switch (a.kind) {
    case Anchor::Kind::None: break;
    case Anchor::Kind::Edge:
        a.edge = doc::edgeRefFrom(j.at("edge"));
        if (j.contains("hint")) {
            a.hint = j.at("hint").get<std::array<double, 3>>();
        }
        break;
    case Anchor::Kind::Harness: a.harnessLine = j.at("line").get<std::string>(); break;
    case Anchor::Kind::Face: a.face = doc::faceRefFrom(j.at("face")); break;
    case Anchor::Kind::SketchPoint:
    case Anchor::Kind::SketchCurve:
        a.sketch = uuid(j, "sketch");
        a.entity = j.value("entity", sketch::Id{0});
        break;
    }
    return a;
}

json viewJson(const View& v, const QDir& folder) {
    json j{{"id", idOf(v.id)}, {"name", str(v.name)}, {"kind", nameIn(kViewKinds, v.kind)}, {"at", pointJson(v.at)}};
    switch (v.kind) {
    case ViewKind::Harness:
        j["route"] = idOf(v.harness.feature);
        j["trunk"] = idOf(v.harness.trunk);
        j["compact"] = v.harness.compact;
        j["single"] = v.harness.single;
        j["reverse"] = v.harness.reverse;
        if (v.harness.edits) j["arranged"] = editsJson(*v.harness.edits);
        [[fallthrough]];
    case ViewKind::Model: {
        const QString absolute = QDir::cleanPath(QFileInfo(v.file).absoluteFilePath());
        j["file"] = str(folder.relativeFilePath(absolute));
        j["absolute"] = str(absolute);
        if (!v.configuration.isEmpty()) {
            j["configuration"] = str(v.configuration);
        }
        if (!v.fileId.isNull()) {
            j["fileId"] = idOf(v.fileId);
        }
        j["orientation"] = nameIn(kOrientationNames, v.orientation);
        if (v.turns != 0) {
            j["turns"] = v.turns;
        }
        break;
    }
    case ViewKind::Projected: j["side"] = nameIn(kSides, v.side); break;
    case ViewKind::Section:
        j["from"] = pointJson(v.from);
        j["to"] = pointJson(v.to);
        break;
    case ViewKind::Detail:
        j["center"] = pointJson(v.center);
        j["radius"] = v.radius;
        break;
    }
    if (!v.parent.isNull()) {
        j["parent"] = idOf(v.parent);
    }
    if (!v.label.isEmpty()) {
        j["label"] = str(v.label);
    }
    if (v.scale) {
        j["scale"] = *v.scale;
    }
    if (!v.aligned) {
        j["aligned"] = false;
    }
    if (v.kind == ViewKind::Section) {
        j["cutAll"] = v.cutAll;
    }
    j["hiddenLines"] = v.hiddenLines;
    j["tangentLines"] = v.tangentLines;
    if (v.flatPattern) {
        j["flatPattern"] = true;
        j["bendTable"] = v.bendTable;
    }
    if (!v.exploded.isNull()) {
        j["exploded"] = idOf(v.exploded);
    }
    return j;
}

double scaleFrom(const json& j, const char* key) {
    const double scale = j.value(key, 1.0);
    if (!(scale > 1e-6 && scale < 1e6)) {
        throw std::runtime_error("a scale is out of range");
    }
    return scale;
}

View viewFrom(const json& j, const QDir& folder) {
    View v;
    v.id = uuidOrNew(j, "id");
    v.name = qstr(j, "name");
    v.kind = valueOf(j, "kind", kViewKinds, ViewKind::Model);
    v.at = pointFrom(j.at("at"));
    v.parent = uuid(j, "parent");
    if (v.kind == ViewKind::Harness)
        v.harness = {uuid(j, "route"), uuid(j, "trunk"), j.value("compact", false), j.value("single", false),
                     j.value("reverse", false)};
    if (v.kind == ViewKind::Harness && j.contains("arranged")) v.harness.edits = readEdits(j.at("arranged"));
    if (v.hasSource()) {
        // The path next to the drawing first (the folder moved together), then where it was.
        const QString relative = QDir::cleanPath(folder.absoluteFilePath(qstr(j, "file")));
        const QString absolute = qstr(j, "absolute");
        const bool elsewhere = !absolute.isEmpty() && !QFileInfo::exists(relative) && QFileInfo::exists(absolute);
        v.file = elsewhere ? absolute : relative;
        if (elsewhere) {
            v.instead = QObject::tr("%1 is not there, so the file it was saved with is used: %2. Put the missing file there "
                                    "and open the drawing again, or save the drawing to go on with this one.")
                            .arg(QDir::toNativeSeparators(relative), QDir::toNativeSeparators(absolute));
        }
        v.fileId = uuid(j, "fileId");
        v.configuration = qstr(j, "configuration");
        v.orientation = valueOf(j, "orientation", kOrientationNames, Orientation::Front);
        v.turns = ((j.value("turns", 0) % 4) + 4) % 4;
    }
    v.side = valueOf(j, "side", kSides, Side::Right);
    v.from = pointFrom(j, "from");
    v.to = pointFrom(j, "to");
    v.center = pointFrom(j, "center");
    v.radius = j.value("radius", 10.0);
    v.label = qstr(j, "label");
    if (j.contains("scale")) {
        v.scale = scaleFrom(j, "scale");
    }
    v.aligned = j.value("aligned", true);
    v.cutAll = j.value("cutAll", v.kind == ViewKind::Section); // drawings from before had no choice
    v.hiddenLines = j.value("hiddenLines", true);
    v.tangentLines = j.value("tangentLines", true);
    v.flatPattern = j.value("flatPattern", false);
    v.bendTable = j.value("bendTable", false);
    v.exploded = uuid(j, "exploded");
    return v;
}

json annotationJson(const Annotation& a) {
    json j{{"id", idOf(a.id)}, {"type", nameIn(kAnnotationTypes, a.type)}, {"place", pointJson(a.place)}};
    if (!a.view.isNull()) {
        j["view"] = idOf(a.view);
    }
    if (a.anchors[0].kind != Anchor::Kind::None) {
        json anchors = json::array({anchorJson(a.anchors[0])});
        if (a.anchors[1].kind != Anchor::Kind::None) {
            anchors.push_back(anchorJson(a.anchors[1]));
        }
        j["anchors"] = std::move(anchors);
    }
    if (a.type == AnnotationType::Dimension) {
        j["dimension"] = nameIn(kDimensionTypes, a.dimension);
    }
    if (a.tolerance.kind != Tolerance::Kind::None) {
        j["tolerance"] = {{"kind", nameIn(kTolerances, a.tolerance.kind)},
                          {"upper", a.tolerance.upper},
                          {"lower", a.tolerance.lower}};
    }
    if (a.decimals >= 0) {
        j["decimals"] = a.decimals;
    }
    if (a.type == AnnotationType::Dimension && a.value > 0.0) { // shown when there is nothing to measure any more
        j["lastValue"] = a.value;
    }
    const auto text = [&j](const char* key, const QString& value) {
        if (!value.isEmpty()) {
            j[key] = str(value);
        }
    };
    text("lastText", a.said);
    text("prefix", a.prefix);
    text("suffix", a.suffix);
    text("text", a.text);
    if (a.textHeight > 0.0) {
        j["textHeight"] = a.textHeight;
    }
    if (a.count != 1) {
        j["count"] = a.count;
    }
    if (!a.component.isNull()) {
        j["component"] = idOf(a.component);
    }
    if (a.type == AnnotationType::Table) {
        j["bom"] = a.bom;
        if (a.holes) {
            j["holes"] = true;
        }
        j["partsOnly"] = a.bomKind != assembly::BomKind::TopLevel;
        if (a.bomKind == assembly::BomKind::WithBoards) {
            j["boardParts"] = true;
        }
        json rows = json::array();
        for (const QStringList& row : a.cells) {
            json cells = json::array();
            for (const QString& cell : row) {
                cells.push_back(str(cell));
            }
            rows.push_back(std::move(cells));
        }
        j["cells"] = std::move(rows);
        j["columns"] = a.columns;
    }
    if (a.type == AnnotationType::Sketch) {
        json curves = json::array();
        for (const Curve2& c : a.curves) {
            curves.push_back(curveJson(c));
        }
        j["curves"] = std::move(curves);
        j["style"] = nameIn(kSketchStyles, a.style);
    }
    return j;
}

Annotation annotationFrom(const json& j) {
    Annotation a;
    a.id = uuidOrNew(j, "id");
    a.type = valueOf(j, "type", kAnnotationTypes, AnnotationType::Note);
    a.place = pointFrom(j.at("place"));
    a.view = uuid(j, "view");
    if (j.contains("anchors")) {
        const json& anchors = j.at("anchors");
        for (size_t i = 0; i < std::min<size_t>(anchors.size(), 2); ++i) {
            a.anchors[i] = anchorFrom(anchors.at(i));
        }
    }
    a.dimension = valueOf(j, "dimension", kDimensionTypes, DimensionType::Horizontal);
    if (j.contains("tolerance")) {
        const json& t = j.at("tolerance");
        a.tolerance = {valueOf(t, "kind", kTolerances, Tolerance::Kind::None), t.value("upper", 0.0), t.value("lower", 0.0)};
    }
    a.decimals = std::clamp(j.value("decimals", -1), -1, 8);
    a.value = std::max(0.0, j.value("lastValue", 0.0));
    a.said = qstr(j, "lastText");
    a.prefix = qstr(j, "prefix");
    a.suffix = qstr(j, "suffix");
    a.text = qstr(j, "text");
    a.textHeight = j.value("textHeight", 0.0);
    a.count = j.value("count", 1);
    a.component = uuid(j, "component");
    a.bom = j.value("bom", true);
        a.holes = j.value("holes", false);
    a.bomKind = j.value("boardParts", false) ? assembly::BomKind::WithBoards
                : j.value("partsOnly", false) ? assembly::BomKind::PartsOnly
                                              : assembly::BomKind::TopLevel;
    if (j.contains("cells")) {
        for (const json& row : j.at("cells")) {
            QStringList cells;
            for (const json& cell : row) {
                cells << QString::fromStdString(cell.get<std::string>());
            }
            a.cells.push_back(std::move(cells));
        }
    }
    a.columns = j.value("columns", std::vector<double>{});
    if (j.contains("curves")) {
        for (const json& c : j.at("curves")) {
            a.curves.push_back(curveFrom(c));
        }
    }
    a.style = valueOf(j, "style", kSketchStyles, SketchStyle::Thick);
    return a;
}

} // namespace

json toJson(const SheetFormat& f) {
    json lines = json::array(), texts = json::array();
    for (const FormatLine& l : f.lines) {
        lines.push_back({{"line", json::array({l.a.x, l.a.y, l.b.x, l.b.y})}, {"thick", l.thick}});
    }
    for (const FormatText& t : f.texts) {
        texts.push_back({{"at", pointJson(t.at)},
                         {"text", str(t.text)},
                         {"height", t.height},
                         {"align", nameIn(kAligns, t.align)},
                         {"width", t.width}});
    }
    return {{"lines", std::move(lines)}, {"texts", std::move(texts)}, {"area", boxJson(f.area)}, {"title", boxJson(f.title)}};
}

SheetFormat formatFrom(const json& j) {
    SheetFormat f;
    for (const json& l : j.at("lines")) {
        const json& n = l.at("line");
        f.lines.push_back({pointFrom(n), {n.at(2).get<double>(), n.at(3).get<double>()}, l.value("thick", false)});
    }
    for (const json& t : j.at("texts")) {
        f.texts.push_back({pointFrom(t.at("at")), qstr(t, "text"), t.value("height", 2.5),
                           valueOf(t, "align", kAligns, TextAlign::Left), t.value("width", 0.0)});
    }
    f.area = boxFrom(j.at("area"));
    f.title = boxFrom(j.at("title"));
    return f;
}

namespace {

// What is drawn of a view, for when its model is not there.
json linesJson(const View& v) {
    const Projection& p = *v.projection;
    json lines = json::array(), cuts = json::array();
    // So that opening it again need not work them out; of quick ones the lines alone.
    std::optional<StoredProjection> from;
    if (v.part && v.made.part == v.part && !v.flatPattern && p.seconds > 0.1 && p.error.empty() && !p.stopped) {
        ProjectionOptions options;
        options.hidden = v.made.hidden;
        options.section = v.made.section;
        from = stored(p, projectionKey(visibleBodies(*v.part), v.made.axes, options));
    }
    for (size_t i = 0; i < p.lines.size(); ++i) {
        const ViewLine& l = p.lines[i];
        json line = json::array({static_cast<int>(l.kind), curveJson(l.curve)});
        if (from) {
            line.insert(line.end(), {l.body, from->from[i][0], from->from[i][1]});
        }
        lines.push_back(std::move(line));
    }
    for (const CutFace& c : p.cuts) {
        json loops = json::array();
        for (const std::vector<P2>& loop : c.loops) {
            loops.push_back(flat(loop));
        }
        cuts.push_back({{"body", c.body}, {"loops", std::move(loops)}});
    }
    json out{{"lines", std::move(lines)}, {"cuts", std::move(cuts)}, {"box", boxJson(p.box)}};
    if (v.picture) out["harness"] = pictureJson(*v.picture);
    if (v.mass > 0.0) {
        out["mass"] = v.mass;
    }
    if (from && !from->key.empty()) {
        out["of"] = {{"key", from->key}, {"code", doc::buildKey()}, {"edges", from->edges}, {"exact", p.exact}, {"seconds", p.seconds}};
    }
    return out;
}

void readLines(View& v, const json& j) {
    auto p = std::make_shared<Projection>();
    auto from = std::make_shared<StoredProjection>();
    for (const json& l : j.at("lines")) {
        ViewLine line;
        line.kind = static_cast<LineKind>(std::clamp(l.at(0).get<int>(), 0, static_cast<int>(LineKind::HiddenSilhouette)));
        line.curve = curveFrom(l.at(1));
        if (l.size() > 4) {
            line.body = l.at(2).get<int>();
            from->from.push_back({l.at(3).get<int>(), l.at(4).get<int>()});
        }
        p->lines.push_back(std::move(line));
    }
    if (j.contains("of") && j.at("of").value("code", std::string()) == doc::buildKey()) {
        const json& of = j.at("of");
        from->key = of.value("key", std::string());
        from->edges = of.value("edges", std::vector<int>());
        p->exact = of.value("exact", true);
        p->seconds = of.value("seconds", 0.0);
        v.kept = std::move(from);
    }
    for (const json& c : j.at("cuts")) {
        CutFace cut;
        cut.body = c.value("body", 0);
        for (const json& loop : c.at("loops")) {
            cut.loops.push_back(pointsFrom(loop));
        }
        p->cuts.push_back(std::move(cut));
    }
    if (v.kind == ViewKind::Harness && j.contains("harness"))
        v.picture = readPicture(j.at("harness"), p->lines.size());
    p->box = boxFrom(j.at("box"));
    v.projection = std::move(p);
    v.mass = j.value("mass", 0.0);
}

json geometryJson(const Annotation& a) {
    json out = json::array();
    for (const std::shared_ptr<const AnchorGeometry>& g : a.geometry) {
        if (!g || !g->found()) {
            continue;
        }
        json j{{"center", pointJson(g->center)}, {"radius", g->radius}, {"length", g->length}};
        if (g->point) {
            j["point"] = pointJson(*g->point);
        }
        if (g->curve) {
            j["curve"] = curveJson(*g->curve);
        }
        if (g->round) {
            j["round"] = true;
        }
        if (g->across) {
            j["axis"] = pointJson(g->axis);
        }
        out.push_back(std::move(j));
    }
    return out;
}

void readGeometry(Annotation& a, const json& j) {
    for (size_t i = 0; i < std::min<size_t>(j.size(), 2); ++i) {
        const json& from = j.at(i);
        auto g = std::make_shared<AnchorGeometry>();
        g->status = kernel::RefStatus::Exact;
        g->center = pointFrom(from, "center");
        g->radius = from.value("radius", 0.0);
        g->length = from.value("length", 0.0);
        if (from.contains("point")) {
            g->point = pointFrom(from.at("point"));
        }
        if (from.contains("curve")) {
            g->curve = curveFrom(from.at("curve"));
        }
        g->round = from.value("round", false);
        if (from.contains("axis")) {
            g->across = true;
            g->axis = pointFrom(from.at("axis"));
        }
        a.geometry[i] = std::move(g);
    }
}

// Schema 2 adds the harness kind. Existing view and annotation records stay unchanged.
void migrate(json& /*model*/, int /*schema*/) {}

} // namespace

bool isDrawingFile(const QString& path) {
    return QFileInfo(path).suffix().compare(QLatin1String(kDrawingExtension), Qt::CaseInsensitive) == 0;
}

bool saveDrawing(const DrawingModel& m, const QString& path, QString* error, const QByteArray& thumbnail) {
    const QDir folder = QFileInfo(path).absoluteDir();
    json model;
    model["fileId"] = idOf(m.fileId);
    model["standard"] = m.standard == DraftingStandard::Iso ? "iso" : "ansi";
    model["firstAngle"] = m.firstAngle;
    model["units"] = {{"system", units::systemName(m.units.system)},
                      {"decimals", m.units.decimals},
                      {"angleDecimals", m.units.angleDecimals}};
    json properties = json::array();
    for (const doc::CustomProperty& p : m.properties) {
        properties.push_back({{"name", str(p.name)}, {"value", str(p.value)}});
    }
    model["properties"] = std::move(properties);
    model["viewCount"] = m.viewCount;
    model["sheetCount"] = m.sheetCount;

    json sheets = json::array(), cachedViews = json::object(), cachedAnchors = json::object();
    size_t views = 0, annotations = 0;
    for (const Sheet& s : m.sheets) {
        json j{{"id", idOf(s.id)}, {"name", str(s.name)}, {"paper", nameIn(kPapers, s.paper)}, {"scale", s.scale}};
        if (s.portrait) {
            j["portrait"] = true;
        }
        if (s.format) {
            j["format"] = toJson(*s.format);
        }
        json viewList = json::array(), annotationList = json::array();
        for (const View& v : s.views) {
            viewList.push_back(viewJson(v, folder));
            if (v.projection && v.kind != ViewKind::Detail) {
                cachedViews[idOf(v.id)] = linesJson(v);
            }
        }
        for (const Annotation& a : s.annotations) {
            annotationList.push_back(annotationJson(a));
            if (json g = geometryJson(a); !g.empty()) {
                cachedAnchors[idOf(a.id)] = std::move(g);
            }
        }
        views += s.views.size();
        annotations += s.annotations.size();
        j["views"] = std::move(viewList);
        j["annotations"] = std::move(annotationList);
        sheets.push_back(std::move(j));
    }
    model["sheets"] = std::move(sheets);
    if (!m.addonData.empty()) {
        if (json addons = json::parse(m.addonData, nullptr, false); !addons.is_discarded()) {
            model["addons"] = std::move(addons);
        }
    }

    if (!doc::allFinite(model, error)) {
        return false;
    }
    const bool harness = std::ranges::any_of(m.sheets, [](const Sheet& s) {
        return std::ranges::any_of(s.views, [](const View& v) { return v.kind == ViewKind::Harness; });
    });
    const json manifest{{"format", "BrokenLiquid"},
                        {"type", "drawing"},
                        {"schema", harness ? kDrawingSchema : 1},
                        {"app", kVersion},
                        {"build", kBuildId},
                        {"saved", str(QDateTime::currentDateTimeUtc().toString(Qt::ISODate))}};
    const json cached{{"views", std::move(cachedViews)}, {"annotations", std::move(cachedAnchors)}};
    doc::ArchiveEntries entries{{QStringLiteral("manifest.json"), QByteArray::fromStdString(manifest.dump(2))},
                                {QStringLiteral("model.json"), QByteArray::fromStdString(model.dump(1))},
                                {QString::fromLatin1(doc::kViewsEntry), QByteArray::fromStdString(cached.dump())}};
    entries.insert(entries.end(), m.addonFiles.begin(), m.addonFiles.end());
    if (!thumbnail.isEmpty()) {
        entries.emplace_back(QString::fromLatin1(doc::kThumbnailEntry), thumbnail);
    }
    if (!doc::writeArchive(path, entries, error)) {
        return false;
    }
    spdlog::info("saved drawing {} ({} sheets, {} views, {} annotations)", path.toStdString(), m.sheets.size(), views,
                 annotations);
    return true;
}

LoadedDrawing loadDrawing(const QString& path) {
    LoadedDrawing out;
    const QString fileName = QFileInfo(path).fileName();
    QString damaged;
    const std::optional<std::map<QString, QByteArray>> archive = doc::readArchive(path, &damaged);
    if (!archive) {
        out.error = !damaged.isEmpty() ? damaged : QObject::tr("%1 is not a BrokenLiquid drawing file.").arg(fileName);
        return out;
    }
    const auto entry = [&archive](const QString& name) {
        const auto it = archive->find(name);
        return it == archive->end() ? QByteArray() : it->second;
    };
    try {
        const json manifest = json::parse(entry(QStringLiteral("manifest.json")).toStdString());
        if (manifest.value("format", std::string()) != "BrokenLiquid" || manifest.value("type", std::string()) != "drawing") {
            out.error = QObject::tr("%1 is not a BrokenLiquid drawing file.").arg(fileName);
            return out;
        }
        const int schema = manifest.value("schema", 0);
        if (schema > kDrawingSchema) {
            out.error = QObject::tr("%1 was made with a newer version of BrokenLiquid (%2). Update to open it.")
                            .arg(fileName, QString::fromStdString(manifest.value("app", std::string("?"))));
            return out;
        }
        json model = json::parse(entry(QStringLiteral("model.json")).toStdString());
        migrate(model, schema);

        DrawingModel& m = out.model;
        if (const QUuid id = uuid(model, "fileId"); !id.isNull()) {
            m.fileId = id;
        }
        m.standard = model.value("standard", std::string("iso")) == "ansi" ? DraftingStandard::Ansi : DraftingStandard::Iso;
        m.firstAngle = model.value("firstAngle", m.standard == DraftingStandard::Iso);
        if (model.contains("units")) {
            const json& u = model.at("units");
            m.units.system = units::systemFromName(u.value("system", std::string("mm"))).value_or(UnitSystem::Millimetre);
            m.units.decimals = u.value("decimals", 2);
            m.units.angleDecimals = u.value("angleDecimals", 2);
        }
        for (const json& j : model.value("properties", json::array())) {
            m.properties.push_back({qstr(j, "name"), qstr(j, "value")});
        }
        m.viewCount = model.value("viewCount", 0);
        m.sheetCount = model.value("sheetCount", 1);

        const QDir folder = QFileInfo(path).absoluteDir();
        m.sheets.clear();
        for (const json& j : model.value("sheets", json::array())) {
            Sheet s;
            s.id = uuidOrNew(j, "id");
            s.name = qstr(j, "name");
            s.paper = valueOf(j, "paper", kPapers, Paper::A3);
            s.portrait = j.value("portrait", false);
            s.scale = scaleFrom(j, "scale");
            if (j.contains("format")) {
                s.format = formatFrom(j.at("format"));
            }
            for (const json& v : j.value("views", json::array())) {
                s.views.push_back(viewFrom(v, folder));
            }
            for (const json& a : j.value("annotations", json::array())) {
                s.annotations.push_back(annotationFrom(a));
            }
            m.sheets.push_back(std::move(s));
        }
        if (m.sheets.empty()) {
            m.sheets.emplace_back();
            m.sheets.back().name = QObject::tr("Sheet1");
        }
        if (model.contains("addons")) {
            m.addonData = model.at("addons").dump();
        }
        for (const auto& [name, bytes] : *archive) {
            if (name.startsWith(QLatin1String("addons/"))) {
                m.addonFiles.emplace_back(name, bytes);
            }
        }
    } catch (const std::exception& e) {
        spdlog::warn("cannot read drawing {}: {}", path.toStdString(), e.what());
        out.error = QObject::tr("%1 could not be read: %2").arg(fileName, doc::readProblem(e));
        out.model = {};
        return out;
    }
    try { // only a copy of what the models give: without it the views are empty until those are there
        const json cached = json::parse(entry(QString::fromLatin1(doc::kViewsEntry)).toStdString());
        const json views = cached.value("views", json::object()), anchors = cached.value("annotations", json::object());
        for (Sheet& s : out.model.sheets) {
            for (View& v : s.views) {
                if (const auto it = views.find(idOf(v.id)); it != views.end()) {
                    readLines(v, *it);
                }
            }
            for (Annotation& a : s.annotations) {
                if (const auto it = anchors.find(idOf(a.id)); it != anchors.end()) {
                    readGeometry(a, *it);
                }
            }
        }
    } catch (const std::exception& e) {
        spdlog::warn("drawing {}: its saved view lines cannot be read: {}", path.toStdString(), e.what());
    }
    out.ok = true;
    spdlog::info("opened drawing {} ({} sheets)", path.toStdString(), out.model.sheets.size());
    return out;
}

DrawingModel templateOf(const DrawingModel& model) {
    DrawingModel t = model;
    t.fileId = QUuid::createUuid();
    t.viewCount = 0;
    t.addonData.clear();
    t.addonFiles.clear();
    for (Sheet& s : t.sheets) {
        s.views.clear();
        std::erase_if(s.annotations, [](const Annotation& a) { return !a.view.isNull() || a.type == AnnotationType::Table; });
    }
    std::erase_if(t.properties, [](const doc::CustomProperty& p) { // about one drawing
        static const QStringList own{QStringLiteral("title"),    QStringLiteral("partnumber"),  QStringLiteral("date"),
                                     QStringLiteral("revision"), QStringLiteral("description"), QStringLiteral("material")};
        QString name = p.name;
        return own.contains(name.remove(QLatin1Char(' ')).toLower());
    });
    return t;
}

DrawingModel fromTemplate(const DrawingModel& model) {
    DrawingModel d = model;
    d.fileId = QUuid::createUuid();
    for (Sheet& s : d.sheets) {
        s.id = QUuid::createUuid();
        for (Annotation& a : s.annotations) {
            a.id = QUuid::createUuid();
        }
    }
    return d;
}

} // namespace bl::drawing
