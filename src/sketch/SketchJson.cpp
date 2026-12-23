// Sketch <-> JSON for native part files. Field names are part of the file format: add, never rename.

#include "sketch/Sketch.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>

namespace bl::sketch {
namespace {

const char* curveTypeName(CurveType t) {
    switch (t) {
    case CurveType::Line: return "line";
    case CurveType::Circle: return "circle";
    case CurveType::Arc: return "arc";
    case CurveType::Spline: return "spline";
    case CurveType::Ellipse: return "ellipse";
    case CurveType::Conic: return "conic";
    }
    return "line";
}

// A damaged or hand-edited file must not reach the solver, which reads a curve's points without
// looking: every id once (and below `next`, so new items never reuse one), every curve's points
// there, every relation's references there, coordinates finite.
void check(const Sketch& s, Id next) {
    enum class Kind { Point, Curve, Constraint, Text, Pattern };
    std::map<Id, Kind> ids;
    auto fresh = [&](Id id, Kind kind, const char* what) {
        if (id <= 0 || id >= next || !ids.emplace(id, kind).second) {
            throw std::runtime_error(std::string("a ") + what + " has a bad or repeated id (" + std::to_string(id) + ")");
        }
    };
    auto isPoint = [&](Id id) {
        const auto it = ids.find(id);
        return it != ids.end() && it->second == Kind::Point;
    };
    for (const Point& p : s.points()) {
        fresh(p.id, Kind::Point, "point");
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            throw std::runtime_error("point " + std::to_string(p.id) + " has no valid position");
        }
    }
    for (const Curve& c : s.curves()) {
        fresh(c.id, Kind::Curve, "curve");
        if (c.type == CurveType::Spline) {
            const std::string name = "spline " + std::to_string(c.id);
            if (c.points.size() < (c.closed ? 3u : 2u) || c.degree < 1 || c.degree > 5) {
                throw std::runtime_error(name + " has too few points or no valid degree");
            }
            if (!std::all_of(c.points.begin(), c.points.end(), isPoint) ||
                (c.startHandle && !isPoint(c.startHandle)) || (c.endHandle && !isPoint(c.endHandle))) {
                throw std::runtime_error(name + " is missing one of its points");
            }
            const bool endsRight = c.closed ? c.p1 == 0 && c.p2 == 0 : c.p1 == c.points.front() && c.p2 == c.points.back();
            if (!endsRight || ((c.startHandle || c.endHandle) && (!c.fit || c.closed)) || c.center != 0) {
                throw std::runtime_error(name + " does not hold together");
            }
            if (!std::all_of(c.knots.begin(), c.knots.end(), [](double k) { return std::isfinite(k); })) {
                throw std::runtime_error(name + " has no valid knots");
            }
            continue;
        }
        if (c.type == CurveType::Ellipse || c.type == CurveType::Conic) {
            const bool ellipse = c.type == CurveType::Ellipse;
            const std::string name = (ellipse ? "ellipse " : "conic ") + std::to_string(c.id);
            const bool partial = c.p1 != 0 || c.p2 != 0;
            const bool whole = ellipse ? c.points.size() == 2 && isPoint(c.center) && (!partial || (isPoint(c.p1) && isPoint(c.p2)))
                                       : c.points.size() == 1 && isPoint(c.p1) && isPoint(c.p2) && c.center == 0;
            if (!whole || !std::all_of(c.points.begin(), c.points.end(), isPoint)) {
                throw std::runtime_error(name + " is missing one of its points");
            }
            if (!ellipse && !(c.rho > 0.0 && c.rho < 1.0)) {
                throw std::runtime_error(name + " has no valid rho");
            }
            continue;
        }
        const bool ends = c.type != CurveType::Circle;
        const bool centre = c.type != CurveType::Line;
        if ((ends && (!isPoint(c.p1) || !isPoint(c.p2))) || (centre && !isPoint(c.center))) {
            throw std::runtime_error("curve " + std::to_string(c.id) + " is missing one of its points");
        }
        if (c.type == CurveType::Circle && !(std::isfinite(c.radius) && c.radius > 0.0)) {
            throw std::runtime_error("circle " + std::to_string(c.id) + " has no valid radius");
        }
    }
    for (const Text& t : s.texts()) {
        fresh(t.id, Kind::Text, "text");
        const std::string name = "text " + std::to_string(t.id);
        if (!(t.height > 0.0) || !std::isfinite(t.height) || !std::isfinite(t.angle)) {
            throw std::runtime_error(name + " has no valid size or angle");
        }
        const Point* anchor = s.point(t.anchor);
        const Curve* along = s.curve(t.along);
        const bool placed = t.along ? along && (along->type == CurveType::Line || along->type == CurveType::Arc) && !t.anchor
                                    : anchor && anchor->owner == t.id;
        size_t contours = 0;
        for (const Glyph& g : t.glyphs) {
            for (const TextContour& c : g.contours) {
                const bool fits = c.degree >= 1 && c.degree <= 3 && c.poles.size() >= static_cast<size_t>(c.degree) + 1 &&
                                  (c.poles.size() - 1) % static_cast<size_t>(c.degree) == 0;
                contours += fits ? 1 : 0;
                for (const P2& q : c.poles) {
                    if (!std::isfinite(q.x) || !std::isfinite(q.y)) {
                        throw std::runtime_error(name + " has a letter with no valid outline");
                    }
                }
            }
        }
        const bool own = std::all_of(t.curves.begin(), t.curves.end(), [&](Id c) {
            const Curve* k = s.curve(c);
            return k && k->text == t.id && k->type == CurveType::Spline;
        });
        if (!placed || !own || contours != t.curves.size()) {
            throw std::runtime_error(name + " does not hold together");
        }
    }
    for (const Curve& c : s.curves()) {
        if (c.text) {
            const Text* t = s.text(c.text);
            if (!t || std::find(t->curves.begin(), t->curves.end(), c.id) == t->curves.end()) {
                throw std::runtime_error("curve " + std::to_string(c.id) + " belongs to no text");
            }
        }
    }
    std::set<Id> copies;
    for (const Pattern& p : s.patterns()) {
        fresh(p.id, Kind::Pattern, "pattern");
        const std::string name = "pattern " + std::to_string(p.id);
        auto line = [&](Id id) {
            const Curve* k = s.curve(id);
            return id == 0 || (k && k->type == CurveType::Line && !k->text);
        };
        const bool linear = p.kind == PatternKind::Linear;
        const bool placed = linear ? line(p.along) && line(p.along2) && p.center == 0 && p.count2 >= 1
                                   : s.point(p.center) && p.along == 0 && p.along2 == 0 && p.count2 == 1;
        const bool sizes = std::isfinite(p.angle) && std::isfinite(p.angle2) && std::isfinite(p.spacing) &&
                           std::isfinite(p.spacing2) && std::isfinite(p.sweep) && p.count >= 1 &&
                           p.count <= 10000 && p.count2 <= 10000;
        const bool seeds = std::all_of(p.seeds.begin(), p.seeds.end(), [&](Id id) {
            const Curve* k = s.curve(id);
            const Point* q = s.point(id);
            return (k && !k->text) || (q && q->owner == 0 && id != s.origin());
        });
        if (!placed || !sizes || !seeds) {
            throw std::runtime_error(name + " does not hold together");
        }
        for (const PatternCopy& c : p.copies) {
            if (c.items.size() != p.seeds.size() || c.i < 0 || c.j < 0 || (c.i == 0 && c.j == 0)) {
                throw std::runtime_error(name + " has a copy that does not fit it");
            }
            for (Id item : c.items) {
                const Curve* k = s.curve(item);
                const Point* q = s.point(item);
                const bool there = item == 0 || (k && !k->text) || (q && q->owner == 0 && item != s.origin());
                if (!there || (item && (!copies.insert(item).second ||
                                        std::find(p.seeds.begin(), p.seeds.end(), item) != p.seeds.end()))) {
                    throw std::runtime_error(name + " has a copy that is missing or not its own");
                }
            }
        }
    }
    for (const Constraint& k : s.constraints()) {
        fresh(k.id, Kind::Constraint, "relation");
        if (!std::isfinite(k.value)) {
            throw std::runtime_error("relation " + std::to_string(k.id) + " has no valid value");
        }
        for (const Id r : k.refs) {
            const auto it = ids.find(r);
            if (it == ids.end() || it->second == Kind::Constraint || it->second == Kind::Text || it->second == Kind::Pattern) {
                throw std::runtime_error("relation " + std::to_string(k.id) + " refers to a missing item");
            }
        }
    }
}

std::optional<CurveType> curveTypeFrom(const std::string& s) {
    for (CurveType t : {CurveType::Line, CurveType::Circle, CurveType::Arc, CurveType::Spline, CurveType::Ellipse, CurveType::Conic}) {
        if (s == curveTypeName(t)) {
            return t;
        }
    }
    return std::nullopt;
}

std::optional<ConstraintType> constraintTypeFrom(const std::string& s) {
    for (int i = 0; i <= static_cast<int>(ConstraintType::Curvature); ++i) {
        const auto t = static_cast<ConstraintType>(i);
        if (s == typeName(t)) {
            return t;
        }
    }
    return std::nullopt;
}

} // namespace

nlohmann::json Sketch::toJson() const {
    using nlohmann::json;
    json j;
    j["origin"] = m_origin;
    j["next"] = m_next;
    json counters = json::array();
    for (const auto& [kind, n] : m_counters) {
        counters.push_back({kind, n});
    }
    j["counters"] = counters;
    json points = json::array();
    for (const Point& p : m_points) {
        points.push_back({{"id", p.id},
                          {"x", p.x},
                          {"y", p.y},
                          {"number", p.number},
                          {"owner", p.owner},
                          {"fixed", p.fixed},
                          {"construction", p.construction}});
    }
    j["points"] = points;
    json curves = json::array();
    for (const Curve& c : m_curves) {
        json k{{"id", c.id},
               {"type", curveTypeName(c.type)},
               {"number", c.number},
               {"p1", c.p1},
               {"p2", c.p2},
               {"center", c.center},
               {"radius", c.radius},
               {"construction", c.construction}};
        if (c.type == CurveType::Spline) {
            k["points"] = c.points;
            k["degree"] = c.degree;
            k["fit"] = c.fit;
            k["closed"] = c.closed;
            k["startHandle"] = c.startHandle;
            k["endHandle"] = c.endHandle;
            if (!c.knots.empty()) {
                k["knots"] = c.knots;
                k["walls"] = c.cornersOnly ? "corners" : "bends"; // how what is extruded is divided
            }
        } else if (c.type == CurveType::Ellipse || c.type == CurveType::Conic) {
            k["points"] = c.points;
            if (c.type == CurveType::Conic) {
                k["rho"] = c.rho;
            }
        }
        if (c.text) {
            k["text"] = c.text;
        }
        curves.push_back(std::move(k));
    }
    j["curves"] = curves;
    json constraints = json::array();
    for (const Constraint& c : m_constraints) {
        constraints.push_back({{"id", c.id},
                               {"type", typeName(c.type)},
                               {"number", c.number},
                               {"refs", c.refs},
                               {"value", c.value},
                               {"driving", c.driving},
                               {"variant", c.variant},
                               {"anchor", c.anchor},
                               {"labelX", c.labelX},
                               {"labelY", c.labelY}});
        if (c.with) {
            constraints.back()["with"] = c.with;
        }
    }
    j["constraints"] = constraints;
    if (!m_texts.empty()) {
        json texts = json::array();
        for (const Text& t : m_texts) {
            json glyphs = json::array();
            for (const Glyph& g : t.glyphs) {
                json contours = json::array();
                for (const TextContour& c : g.contours) {
                    std::vector<double> poles;
                    for (const P2& q : c.poles) {
                        poles.push_back(q.x);
                        poles.push_back(q.y);
                    }
                    contours.push_back({{"degree", c.degree}, {"poles", poles}});
                }
                glyphs.push_back({{"x", g.x}, {"y", g.y}, {"advance", g.advance}, {"contours", contours}});
            }
            texts.push_back({{"id", t.id},
                             {"number", t.number},
                             {"text", t.text},
                             {"font", t.font},
                             {"bold", t.bold},
                             {"italic", t.italic},
                             {"height", t.height},
                             {"anchor", t.anchor},
                             {"angle", t.angle},
                             {"along", t.along},
                             {"flip", t.flip},
                             {"align", static_cast<int>(t.align)},
                             {"construction", t.construction},
                             {"curves", t.curves},
                             {"glyphs", glyphs}});
        }
        j["texts"] = texts;
    }
    if (!m_patterns.empty()) {
        json patterns = json::array();
        for (const Pattern& p : m_patterns) {
            json copies = json::array();
            for (const PatternCopy& c : p.copies) {
                copies.push_back({{"i", c.i}, {"j", c.j}, {"items", c.items}});
            }
            json skip = json::array();
            for (const auto& [i, k] : p.skip) {
                skip.push_back({i, k});
            }
            patterns.push_back({{"id", p.id},
                                {"number", p.number},
                                {"kind", p.kind == PatternKind::Linear ? "linear" : "circular"},
                                {"seeds", p.seeds},
                                {"along", p.along},
                                {"along2", p.along2},
                                {"angle", p.angle},
                                {"angle2", p.angle2},
                                {"spacing", p.spacing},
                                {"spacing2", p.spacing2},
                                {"count", p.count},
                                {"count2", p.count2},
                                {"center", p.center},
                                {"sweep", p.sweep},
                                {"skip", skip},
                                {"copies", copies}});
        }
        j["patterns"] = patterns;
    }
    return j;
}

std::string Sketch::problem() const {
    try {
        check(*this, m_next);
        return {};
    } catch (const std::exception& e) {
        return e.what();
    }
}

bool Sketch::fromJson(const nlohmann::json& j, Sketch& out, std::string* error) {
    using nlohmann::json;
    try {
        Sketch s;
        s.m_origin = j.at("origin").get<Id>();
        s.m_next = j.at("next").get<Id>();
        s.m_counters.clear();
        for (const auto& kv : j.at("counters")) {
            s.m_counters[kv.at(0).get<int>()] = kv.at(1).get<int>();
        }
        s.m_points.clear();
        for (const auto& p : j.at("points")) {
            Point pt;
            pt.id = p.at("id").get<Id>();
            pt.x = p.at("x").get<double>();
            pt.y = p.at("y").get<double>();
            pt.number = p.value("number", 0);
            pt.owner = p.value("owner", 0);
            pt.fixed = p.value("fixed", false);
            pt.construction = p.value("construction", false);
            s.m_points.push_back(pt);
        }
        for (const auto& c : j.at("curves")) {
            Curve cv;
            cv.id = c.at("id").get<Id>();
            const auto type = curveTypeFrom(c.at("type").get<std::string>());
            if (!type) {
                throw std::runtime_error("unknown curve type " + c.at("type").get<std::string>());
            }
            cv.type = *type;
            cv.number = c.value("number", 0);
            cv.p1 = c.value("p1", 0);
            cv.p2 = c.value("p2", 0);
            cv.center = c.value("center", 0);
            cv.radius = c.value("radius", 0.0);
            cv.construction = c.value("construction", false);
            if (cv.type == CurveType::Spline) {
                cv.points = c.at("points").get<std::vector<Id>>();
                cv.degree = c.value("degree", 3);
                cv.fit = c.value("fit", false);
                cv.closed = c.value("closed", false);
                cv.startHandle = c.value("startHandle", 0);
                cv.endHandle = c.value("endHandle", 0);
                cv.knots = c.value("knots", std::vector<double>{});
                cv.cornersOnly = !cv.knots.empty() && c.value("walls", std::string("corners")) == "corners"; // not in older files, whose letters stay as they were
            } else if (cv.type == CurveType::Ellipse || cv.type == CurveType::Conic) {
                cv.points = c.at("points").get<std::vector<Id>>();
                cv.rho = c.value("rho", 0.5);
            }
            cv.text = c.value("text", 0);
            s.m_curves.push_back(cv);
        }
        for (const auto& c : j.at("constraints")) {
            Constraint k;
            k.id = c.at("id").get<Id>();
            const auto type = constraintTypeFrom(c.at("type").get<std::string>());
            if (!type) {
                throw std::runtime_error("unknown relation " + c.at("type").get<std::string>());
            }
            k.type = *type;
            k.number = c.value("number", 0);
            k.refs = c.at("refs").get<std::vector<Id>>();
            k.value = c.value("value", 0.0);
            k.driving = c.value("driving", true);
            k.variant = c.value("variant", 0);
            k.anchor = c.value("anchor", std::vector<double>{});
            k.labelX = c.value("labelX", 0.0);
            k.labelY = c.value("labelY", 0.0);
            k.with = c.value("with", Id{0});
            s.m_constraints.push_back(k);
        }
        for (const auto& t : j.value("texts", json::array())) {
            Text x;
            x.id = t.at("id").get<Id>();
            x.number = t.value("number", 0);
            x.text = t.value("text", std::string());
            x.font = t.value("font", std::string());
            x.bold = t.value("bold", false);
            x.italic = t.value("italic", false);
            x.height = t.value("height", 5.0);
            x.anchor = t.value("anchor", 0);
            x.angle = t.value("angle", 0.0);
            x.along = t.value("along", 0);
            x.flip = t.value("flip", false);
            x.align = static_cast<TextAlign>(std::clamp(t.value("align", 0), 0, 2));
            x.construction = t.value("construction", false);
            x.curves = t.value("curves", std::vector<Id>{});
            for (const auto& g : t.value("glyphs", json::array())) {
                Glyph glyph;
                glyph.x = g.value("x", 0.0);
                glyph.y = g.value("y", 0.0);
                glyph.advance = g.value("advance", 0.0);
                for (const auto& c : g.value("contours", json::array())) {
                    TextContour contour;
                    contour.degree = c.value("degree", 1);
                    const auto poles = c.value("poles", std::vector<double>{});
                    for (size_t i = 0; i + 1 < poles.size(); i += 2) {
                        contour.poles.push_back({poles[i], poles[i + 1]});
                    }
                    glyph.contours.push_back(std::move(contour));
                }
                x.glyphs.push_back(std::move(glyph));
            }
            s.m_texts.push_back(std::move(x));
        }
        for (const auto& p : j.value("patterns", json::array())) {
            Pattern x;
            x.id = p.at("id").get<Id>();
            x.number = p.value("number", 0);
            x.kind = p.value("kind", std::string("linear")) == "circular" ? PatternKind::Circular : PatternKind::Linear;
            x.seeds = p.value("seeds", std::vector<Id>{});
            x.along = p.value("along", 0);
            x.along2 = p.value("along2", 0);
            x.angle = p.value("angle", 0.0);
            x.angle2 = p.value("angle2", std::numbers::pi / 2.0);
            x.spacing = p.value("spacing", 10.0);
            x.spacing2 = p.value("spacing2", 10.0);
            x.count = p.value("count", 1);
            x.count2 = p.value("count2", 1);
            x.center = p.value("center", 0);
            x.sweep = p.value("sweep", 2.0 * std::numbers::pi);
            for (const auto& k : p.value("skip", json::array())) {
                const auto ij = k.get<std::vector<int>>();
                if (ij.size() == 2) {
                    x.skip.push_back({ij[0], ij[1]});
                }
            }
            for (const auto& c : p.value("copies", json::array())) {
                x.copies.push_back({c.value("i", 0), c.value("j", 0), c.value("items", std::vector<Id>{})});
            }
            s.m_patterns.push_back(std::move(x));
        }
        auto byId = [](const auto& a, const auto& b) { return a.id < b.id; };
        std::stable_sort(s.m_patterns.begin(), s.m_patterns.end(), byId);
        std::stable_sort(s.m_texts.begin(), s.m_texts.end(), byId);
        std::stable_sort(s.m_points.begin(), s.m_points.end(), byId);
        std::stable_sort(s.m_curves.begin(), s.m_curves.end(), byId);
        std::stable_sort(s.m_constraints.begin(), s.m_constraints.end(), byId);
        check(s, s.m_next);
        if (!s.point(s.m_origin)) {
            throw std::runtime_error("the sketch origin is missing");
        }
        out = std::move(s);
        return true;
    } catch (const std::exception& e) {
        if (error) {
            *error = e.what();
        }
        return false;
    }
}

} // namespace bl::sketch
