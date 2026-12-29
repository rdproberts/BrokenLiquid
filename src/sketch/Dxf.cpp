#include "sketch/Dxf.h"

#include "core/ReadNumber.h"
#include "sketch/Geometry.h"

#include "sketch/Spline.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <numbers>
#include <string>
#include <unordered_map>

namespace bl::sketch {
namespace {

constexpr double kPi = std::numbers::pi;
constexpr int kMaxCurves = 100000;
constexpr int kMaxDepth = 8; // blocks inserted in blocks
constexpr int kMaxVisits = 2000000; // entities and copies of blocks looked at: nested MINSERTs multiply
constexpr int kMaxDegree = 25;      // of a spline evaluated as one
constexpr double kFar = 1e12;       // mm from the origin: further is a damaged file

// A number of the file; `fallback` when it is none, or not finite.
double finiteOr(const std::string& text, double fallback) {
    double v = fallback;
    const auto [end, ec] = readNumber(text.data(), text.data() + text.size(), v);
    return ec == std::errc() && std::isfinite(v) ? v : fallback;
}

struct Group {
    int code = 0;
    std::string value;
};

struct Record {
    std::string type; // what code 0 said: "LINE", "SECTION", ...
    std::vector<Group> groups;
    std::vector<Record> vertices; // of an old style POLYLINE

    const std::string* text(int code) const {
        for (const Group& g : groups) {
            if (g.code == code) {
                return &g.value;
            }
        }
        return nullptr;
    }
    double number(int code, double fallback = 0.0) const {
        const std::string* t = text(code);
        return t ? finiteOr(*t, fallback) : fallback;
    }
    int integer(int code, int fallback = 0) const {
        return static_cast<int>(std::clamp(number(code, fallback), -1e9, 1e9));
    }
    // Entities in object coordinates whose plane faces down (extrusion 0, 0, -1): seen from above,
    // x runs the other way.
    bool facesDown() const { return number(230, 1.0) < 0.0; }
};

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

// The pairs of lines of the file (group code, value) gathered into records, each begun by code 0.
bool readRecords(std::string_view dxf, std::vector<Record>& records, std::string& error) {
    std::size_t at = 0;
    const auto nextLine = [&](std::string_view& line) {
        if (at >= dxf.size()) {
            return false;
        }
        const std::size_t end = dxf.find('\n', at);
        line = trimmed(dxf.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
        at = end == std::string_view::npos ? dxf.size() : end + 1;
        return true;
    };
    std::string_view codeLine, value;
    while (nextLine(codeLine)) {
        if (codeLine.empty() && at >= dxf.size()) {
            break;
        }
        if (!nextLine(value)) {
            error = "The DXF file ends in the middle of a value.";
            return false;
        }
        int code = 0;
        const auto [end, ec] = std::from_chars(codeLine.data(), codeLine.data() + codeLine.size(), code);
        if (ec != std::errc() || end != codeLine.data() + codeLine.size()) {
            error = "This is not a DXF file, or not one in text (binary DXF files cannot be read).";
            return false;
        }
        if (code == 0) {
            records.push_back({std::string(value), {}, {}});
        } else if (!records.empty()) {
            records.back().groups.push_back({code, std::string(value)});
        }
    }
    return true;
}

double unitsToMm(int insunits) {
    switch (insunits) {
    case 1: return 25.4;      // inches
    case 2: return 304.8;     // feet
    case 3: return 1609344.0; // miles
    case 5: return 10.0;      // centimetres
    case 6: return 1000.0;    // metres
    case 7: return 1e6;       // kilometres
    case 8: return 2.54e-5;   // microinches
    case 9: return 0.0254;    // mils
    case 10: return 914.4;    // yards
    case 11: return 1e-7;     // angstroms
    case 12: return 1e-6;     // nanometres
    case 13: return 1e-3;     // microns
    case 14: return 100.0;    // decimetres
    case 15: return 1e4;      // decametres
    case 16: return 1e5;      // hectometres
    case 17: return 1e12;     // gigametres
    case 18: return 1.495978707e14;           // astronomical units
    case 19: return 9.4607304725808e18;       // light years
    case 20: return 3.0856775814913673e19;    // parsecs
    case 21: return 1200000.0 / 3937.0;       // US survey feet
    case 22: return 100000.0 / 3937.0;        // US survey inches
    case 23: return 3600000.0 / 3937.0;       // US survey yards
    case 24: return 5280.0 * 1200000.0 / 3937.0; // US survey miles
    default: return 1.0;      // millimetres, or not said
    }
}

// What an entity that has no curves for a sketch is, in words.
std::string kindOf(const std::string& type) {
    static const std::map<std::string, std::string> kinds = {
        {"TEXT", "text"},        {"MTEXT", "text"},           {"ATTRIB", "text"},     {"ATTDEF", "text"},
        {"HATCH", "hatch"},      {"MPOLYGON", "hatch"},       {"DIMENSION", "dimension"}, {"ARC_DIMENSION", "dimension"},
        {"LEADER", "leader"},    {"MULTILEADER", "leader"},   {"TOLERANCE", "tolerance"}, {"POINT", "point"},
        {"SOLID", "filled area"}, {"TRACE", "filled area"},   {"WIPEOUT", "filled area"}, {"IMAGE", "picture"},
        {"OLE2FRAME", "picture"}, {"3DFACE", "3D surface"},   {"MESH", "3D surface"}, {"SURFACE", "3D surface"},
        {"3DSOLID", "3D body"},  {"BODY", "3D body"},         {"REGION", "region"},   {"ACAD_TABLE", "table"},
        {"RAY", "endless line"}, {"XLINE", "endless line"},   {"VIEWPORT", "viewport"}};
    const auto it = kinds.find(type);
    return it == kinds.end() ? "other item" : it->second;
}

struct P {
    double x = 0.0, y = 0.0;
};

// x' = a x + b y + e, y' = c x + d y + f
struct Transform {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

    P operator()(P p) const { return {a * p.x + b * p.y + e, c * p.x + d * p.y + f}; }
    // This one first, then `outer`.
    Transform then(const Transform& o) const {
        return {o.a * a + o.b * c, o.a * b + o.b * d, o.c * a + o.d * c, o.c * b + o.d * d, o.a * e + o.b * f + o.e, o.c * e + o.d * f + o.f};
    }
    double det() const { return a * d - b * c; }
    double scale() const { return std::sqrt(std::abs(det())); }
    // Circles stay circles: the columns are at right angles and as long as each other.
    bool similar() const {
        const double x = a * a + c * c, y = b * b + d * d;
        return std::abs(x - y) <= 1e-9 * x && std::abs(a * b + c * d) <= 1e-9 * x;
    }
};

Transform mirroredX() { return {-1, 0, 0, 1, 0, 0}; }

struct Block {
    P base;
    std::vector<Record> entities;
};

class Builder {
public:
    Builder(Sketch& sketch, DxfImport& result, const std::map<std::string, Block>& blocks)
        : m_sketch(sketch), m_result(result), m_blocks(blocks) {}

    void entities(const std::vector<Record>& list, const Transform& t, int depth) {
        for (const Record& r : list) {
            if (full() || !visit()) {
                return;
            }
            entity(r, t, depth);
        }
    }

    // Blocks were placed so many times that reading them would not end.
    bool tooMuch() const { return m_visits > kMaxVisits; }

    // Ends that meet, as one: Coincident relations.
    void join(double tolerance) { joinEnds(m_sketch, m_ends, tolerance); }

private:
    bool full() const { return m_result.curves() > kMaxCurves; }
    bool visit() { return ++m_visits <= kMaxVisits; }

    // Points far beyond anything drawn (or not numbers once placed) are a damaged file: skipped.
    bool usable(P p) {
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::abs(p.x) <= kFar && std::abs(p.y) <= kFar) {
            return true;
        }
        m_result.leftOut.add("too far away or damaged");
        return false;
    }

    void line(P p, P q, const Transform& t) {
        p = t(p);
        q = t(q);
        if (full() || !usable(p) || !usable(q) || std::hypot(q.x - p.x, q.y - p.y) < 1e-9) {
            return;
        }
        const Id id = m_sketch.addLine(p.x, p.y, q.x, q.y);
        const Curve* c = m_sketch.curve(id);
        m_ends.push_back(c->p1);
        m_ends.push_back(c->p2);
        ++m_result.lines;
    }

    // The arc around `center` counter-clockwise from `start` to `end`.
    void arc(P center, P start, P end, const Transform& t) {
        const double r = std::hypot(start.x - center.x, start.y - center.y);
        if (r < 1e-9) {
            return;
        }
        if (!t.similar()) { // an ellipse after all
            double a0 = std::atan2(start.y - center.y, start.x - center.x);
            double a1 = std::atan2(end.y - center.y, end.x - center.x);
            if (a1 <= a0) {
                a1 += 2 * kPi;
            }
            elliptic(center, {r, 0.0}, {0.0, r}, a0, a1, t);
            return;
        }
        P c = t(center), s = t(start), e = t(end);
        if (full() || !usable(c) || !usable(s) || !usable(e)) {
            return;
        }
        if (t.det() < 0) {
            std::swap(s, e); // a mirror turns it the other way
        }
        const Id id = m_sketch.addArc(c.x, c.y, s.x, s.y, e.x, e.y);
        const Curve* curve = m_sketch.curve(id);
        m_ends.push_back(curve->p1);
        m_ends.push_back(curve->p2);
        ++m_result.arcs;
    }

    void circle(P center, double r, const Transform& t) {
        if (r < 1e-9) {
            return;
        }
        if (!t.similar()) {
            elliptic(center, {r, 0.0}, {0.0, r}, 0.0, 2 * kPi, t);
            return;
        }
        const P c = t(center);
        if (full() || !usable(c) || !usable({r * t.scale(), 0.0})) {
            return;
        }
        m_sketch.addCircle(c.x, c.y, r * t.scale());
        ++m_result.arcs;
    }

    void arcByAngles(P center, double r, double startDeg, double endDeg, const Transform& t) {
        double sweep = std::fmod(endDeg - startDeg, 360.0);
        if (sweep < 0) {
            sweep += 360.0;
        }
        if (sweep < 1e-9 || sweep > 360.0 - 1e-9) {
            circle(center, r, t);
            return;
        }
        const double a0 = startDeg * kPi / 180.0, a1 = endDeg * kPi / 180.0;
        arc(center, {center.x + r * std::cos(a0), center.y + r * std::sin(a0)}, {center.x + r * std::cos(a1), center.y + r * std::sin(a1)}, t);
    }

    // One segment of a polyline: straight, or an arc when it bulges (the tangent of a quarter of its
    // angle; positive: counter-clockwise).
    void segment(P p, P q, double bulge, const Transform& t) {
        if (std::abs(bulge) < 1e-12) {
            line(p, q, t);
            return;
        }
        const double length = std::hypot(q.x - p.x, q.y - p.y);
        if (length < 1e-12) {
            return;
        }
        const double angle = 4.0 * std::atan(bulge);
        const double along = length / 2.0 / std::tan(angle / 2.0); // from the chord's middle to the centre
        const P middle{(p.x + q.x) / 2, (p.y + q.y) / 2};
        const P left{-(q.y - p.y) / length, (q.x - p.x) / length};
        const P center{middle.x + left.x * along, middle.y + left.y * along};
        if (bulge > 0) {
            arc(center, p, q, t);
        } else {
            arc(center, q, p, t);
        }
    }

    struct Vertex {
        P p;
        double bulge = 0.0;
    };

    void polyline(const std::vector<Vertex>& vertices, bool closed, const Transform& t) {
        const std::size_t n = vertices.size();
        for (std::size_t i = 0; i + 1 < n + (closed ? 1 : 0); ++i) {
            segment(vertices[i].p, vertices[(i + 1) % n].p, vertices[i].bulge, t);
        }
    }

    void ellipse(const Record& r, const Transform& t) {
        const P c{r.number(10), r.number(20)};
        const P major{r.number(11), r.number(21)};
        const double ratio = r.number(40, 1.0);
        double t0 = r.number(41, 0.0), t1 = r.number(42, 2 * kPi);
        if (r.facesDown()) { // its parameter runs the other way round
            std::swap(t0, t1);
            t0 = -t0;
            t1 = -t1;
        }
        double span = std::fmod(t1 - t0, 2 * kPi); // at most once round
        if (!(span > 0.0)) {
            span += 2 * kPi;
        }
        // Once round as written to a few places: 6.28318531 is a hair over, 6.283185 a hair under.
        if (t1 - t0 > 2 * kPi - 1e-6 && (span < 1e-6 || span > 2 * kPi - 1e-6)) {
            span = 2 * kPi;
        }
        if (!std::isfinite(span) || !std::isfinite(t0)) {
            m_result.leftOut.add("damaged curve");
            return;
        }
        t0 = std::fmod(t0, 2 * kPi);
        t1 = t0 + span;
        const P minor{-major.y * ratio, major.x * ratio};
        const auto at = [&](double u) { return P{c.x + std::cos(u) * major.x + std::sin(u) * minor.x, c.y + std::cos(u) * major.y + std::sin(u) * minor.y}; };
        if (std::abs(ratio - 1.0) < 1e-9) {
            if (t1 - t0 >= 2 * kPi - 1e-9) {
                circle(c, std::hypot(major.x, major.y), t);
            } else {
                arc(c, at(t0), at(t1), t);
            }
            return;
        }
        elliptic(c, major, minor, t0, t1, t);
    }

    // The ellipse c + cos(s) u + sin(s) v (u and v conjugate half diameters) for s from s0 up to
    // s1 (all of it if that is once round), placed by t: an ellipse again, or a circle or an arc if
    // its axes came out equal.
    void elliptic(P c, P u, P v, double s0, double s1, const Transform& t) {
        const P o = t(c), tu = t({c.x + u.x, c.y + u.y}), tv = t({c.x + v.x, c.y + v.y});
        if (full() || !usable(o) || !usable(tu) || !usable(tv)) {
            return;
        }
        const Id id = addEllipseThrough(m_sketch, {o.x, o.y}, {tu.x - o.x, tu.y - o.y}, {tv.x - o.x, tv.y - o.y}, s0, s1);
        const Curve* k = m_sketch.curve(id);
        if (!k) {
            m_result.leftOut.add("flat ellipse");
            return;
        }
        if (hasEnds(*k)) {
            m_ends.push_back(k->p1);
            m_ends.push_back(k->p2);
        }
        ++(k->type == CurveType::Ellipse ? m_result.ellipses : m_result.arcs);
    }

    // A spline of the sketch: through `points` (fit) or with them as control points, clamped by
    // `knots` (empty: even). Repeated points of a fit spline are left out.
    void addSpline(const std::vector<P>& points, bool fit, int degree, bool closed, std::vector<double> knots, const Transform& t) {
        if (full()) {
            return;
        }
        std::vector<P2> pts;
        for (P p : points) {
            p = t(p);
            if (!usable(p)) {
                return;
            }
            if (fit && !pts.empty() && std::hypot(p.x - pts.back().x, p.y - pts.back().y) < 1e-9) {
                continue;
            }
            pts.push_back({p.x, p.y});
        }
        if (fit && closed && pts.size() > 1 && std::hypot(pts.front().x - pts.back().x, pts.front().y - pts.back().y) < 1e-9) {
            pts.pop_back();
        }
        const Id id = m_sketch.addSpline(pts, fit, degree, closed);
        if (!id) {
            m_result.leftOut.add("damaged curve");
            return;
        }
        Curve* c = m_sketch.curve(id);
        c->knots = std::move(knots);
        if (hasEnds(*c)) {
            m_ends.push_back(c->p1);
            m_ends.push_back(c->p2);
        }
        ++m_result.splines;
    }

    void spline(const Record& r, const Transform& t) {
        const int degree = r.integer(71, 3);
        const bool closed = (r.integer(70) & 1) != 0;
        std::vector<double> knots, weights;
        std::vector<P> control, fit;
        for (const Group& g : r.groups) {
            const double v = finiteOr(g.value, 0.0);
            switch (g.code) {
            case 40: knots.push_back(v); break;
            case 41: weights.push_back(v); break;
            case 10: control.push_back({v, 0.0}); break;
            case 20: if (!control.empty()) control.back().y = v; break;
            case 11: fit.push_back({v, 0.0}); break;
            case 21: if (!fit.empty()) fit.back().y = v; break;
            default: break;
            }
        }
        const std::size_t n = control.size();
        const bool valid = degree >= 1 && degree <= kMaxDegree && n >= static_cast<std::size_t>(degree) + 1 &&
                           knots.size() == n + degree + 1 && std::is_sorted(knots.begin(), knots.end()) &&
                           knots[static_cast<std::size_t>(degree)] < knots[n];
        if (!valid) {
            if (fit.size() >= 2) {
                addSpline(fit, true, 3, closed && fit.size() >= 4, {}, t); // through its fit points
            } else if (control.size() >= 2) {
                addSpline(control, false, std::clamp(degree, 1, 5), false, {}, t);
            } else {
                m_result.leftOut.add("damaged curve");
            }
            return;
        }
        if (weights.size() != n) {
            weights.assign(n, 1.0);
        }
        const bool rational = std::any_of(weights.begin(), weights.end(), [&](double w) {
            return !(std::abs(w - weights.front()) <= 1e-12 * std::abs(weights.front())) || w <= 0.0;
        });
        if (degree == 1 && !rational) { // a polyline
            for (std::size_t i = 1; i < n; ++i) {
                line(control[i - 1], control[i], t);
            }
            return;
        }
        if (!rational && degree <= 5) {
            // Uniform and periodic, its last poles the first ones again: a closed spline as it is.
            const double step = knots[1] - knots[0];
            const double range = knots.back() - knots.front();
            bool periodic = n >= static_cast<std::size_t>(2 * degree) + 1 && step > 0.0;
            for (std::size_t i = 1; periodic && i < knots.size(); ++i) {
                periodic = std::abs(knots[i] - knots[i - 1] - step) <= 1e-9 * range;
            }
            const std::size_t m = n - static_cast<std::size_t>(degree);
            for (std::size_t i = 0; periodic && i < static_cast<std::size_t>(degree); ++i) {
                periodic = std::hypot(control[m + i].x - control[i].x, control[m + i].y - control[i].y) <= 1e-9 * std::max(1.0, range);
            }
            if (periodic) {
                addSpline(std::vector<P>(control.begin(), control.begin() + static_cast<std::ptrdiff_t>(m)), false, degree, true, {}, t);
                return;
            }
            // Otherwise clamped at the ends of its range: the same curve, with knots of its own.
            BSpline b;
            b.degree = degree;
            for (const P& p : control) {
                b.poles.push_back({p.x, p.y});
            }
            b.knots = knots;
            const BSpline clamped = sketch::segment(b, b.first(), b.last());
            std::vector<P> poles;
            for (const P2& p : clamped.poles) {
                poles.push_back({p.x, p.y});
            }
            addSpline(poles, false, clamped.degree, false, clamped.knots, t);
            return;
        }
        // Weighted or of a high degree: a cubic spline through points along it.
        const double u0 = knots[static_cast<std::size_t>(degree)], u1 = knots[n];
        const int samples = std::clamp(static_cast<int>(8 * (n - degree)), 24, 160);
        std::vector<P> points;
        std::vector<std::array<double, 3>> d(static_cast<std::size_t>(degree) + 1);
        for (int s = 0; s <= samples; ++s) {
            const double u = u0 + (u1 - u0) * s / samples;
            std::size_t k = static_cast<std::size_t>(degree);
            while (k + 1 < n && u >= knots[k + 1]) {
                ++k;
            }
            for (int j = 0; j <= degree; ++j) { // de Boor, with the weights
                const std::size_t i = k - static_cast<std::size_t>(degree) + static_cast<std::size_t>(j);
                d[j] = {control[i].x * weights[i], control[i].y * weights[i], weights[i]};
            }
            for (int level = 1; level <= degree; ++level) {
                for (int j = degree; j >= level; --j) {
                    const std::size_t lo = k + static_cast<std::size_t>(j) - static_cast<std::size_t>(degree);
                    const double span = knots[lo + static_cast<std::size_t>(degree) + 1 - static_cast<std::size_t>(level)] - knots[lo];
                    const double alpha = span == 0.0 ? 0.0 : (u - knots[lo]) / span;
                    for (int c = 0; c < 3; ++c) {
                        d[j][c] = (1.0 - alpha) * d[j - 1][c] + alpha * d[j][c];
                    }
                }
            }
            const auto& h = d[static_cast<std::size_t>(degree)];
            if (h[2] != 0.0) {
                points.push_back({h[0] / h[2], h[1] / h[2]});
            }
        }
        const bool loop = points.size() >= 4 && std::hypot(points.front().x - points.back().x, points.front().y - points.back().y) <=
                                                     1e-9 * std::max(1.0, std::hypot(points.front().x, points.front().y));
        addSpline(points, true, 3, loop, {}, t);
        ++m_result.approximated;
    }

    void entity(const Record& r, const Transform& outer, int depth) {
        const Transform t = r.facesDown() && r.type != "LINE" && r.type != "SPLINE" && r.type != "ELLIPSE" ? mirroredX().then(outer) : outer;
        if (r.type == "LINE") {
            line({r.number(10), r.number(20)}, {r.number(11), r.number(21)}, t);
        } else if (r.type == "CIRCLE") {
            circle({r.number(10), r.number(20)}, r.number(40), t);
        } else if (r.type == "ARC") {
            arcByAngles({r.number(10), r.number(20)}, r.number(40), r.number(50), r.number(51), t);
        } else if (r.type == "LWPOLYLINE") {
            std::vector<Vertex> vertices;
            for (const Group& g : r.groups) {
                double v = 0.0;
                readNumber(g.value.data(), g.value.data() + g.value.size(), v);
                if (g.code == 10) {
                    vertices.push_back({{v, 0.0}, 0.0});
                } else if (g.code == 20 && !vertices.empty()) {
                    vertices.back().p.y = v;
                } else if (g.code == 42 && !vertices.empty()) {
                    vertices.back().bulge = v;
                }
            }
            polyline(vertices, (r.integer(70) & 1) != 0, t);
        } else if (r.type == "POLYLINE") {
            const int flags = r.integer(70);
            if (flags & (16 | 64)) { // a mesh of faces
                m_result.leftOut.add("3D surface");
                return;
            }
            std::vector<Vertex> vertices;
            for (const Record& v : r.vertices) {
                if (v.integer(70) & 16) {
                    continue; // a spline's frame, not on the curve
                }
                vertices.push_back({{v.number(10), v.number(20)}, v.number(42)});
            }
            polyline(vertices, (flags & 1) != 0, (flags & 8) ? outer : t); // a 3D polyline is in world coordinates
        } else if (r.type == "ELLIPSE") {
            ellipse(r, t);
        } else if (r.type == "SPLINE") {
            spline(r, t);
        } else if (r.type == "INSERT") {
            const std::string* name = r.text(2);
            const auto block = name ? m_blocks.find(*name) : m_blocks.end();
            if (block == m_blocks.end() || depth >= kMaxDepth) {
                m_result.leftOut.add("block that is not in the file");
                return;
            }
            const double sx = r.number(41, 1.0), sy = r.number(42, 1.0);
            const double angle = r.number(50) * kPi / 180.0;
            const double cs = std::cos(angle), sn = std::sin(angle);
            const P at{r.number(10), r.number(20)};
            const Transform place = Transform{1, 0, 0, 1, -block->second.base.x, -block->second.base.y}
                                        .then(Transform{sx, 0, 0, sy, 0, 0})
                                        .then(Transform{cs, -sn, sn, cs, at.x, at.y});
            // Columns and rows of copies (MINSERT).
            const int columns = std::max(1, r.integer(70, 1)), rows = std::max(1, r.integer(71, 1));
            const double columnStep = r.number(44), rowStep = r.number(45);
            for (int row = 0; row < rows && row < 1000; ++row) {
                for (int column = 0; column < columns && column < 1000; ++column) {
                    if (full() || !visit()) {
                        return;
                    }
                    const double ox = column * columnStep, oy = row * rowStep;
                    const Transform copy = place.then(Transform{1, 0, 0, 1, cs * ox - sn * oy, sn * ox + cs * oy});
                    entities(block->second.entities, copy.then(t), depth + 1);
                }
            }
        } else {
            m_result.leftOut.add(kindOf(r.type));
        }
    }

    Sketch& m_sketch;
    DxfImport& m_result;
    const std::map<std::string, Block>& m_blocks;
    std::vector<Id> m_ends;
    int m_visits = 0;
};

} // namespace

DxfImport addDxf(Sketch& sketch, std::string_view dxf) {
    DxfImport result;
    std::vector<Record> records;
    if (!readRecords(dxf, records, result.error)) {
        return result;
    }

    // Records into blocks and the model's entities; an old style POLYLINE takes its VERTEX records.
    std::map<std::string, Block> blocks;
    std::vector<Record> model;
    double scale = 1.0;
    std::string section;
    std::vector<Record>* into = nullptr;
    Record* polyline = nullptr;
    for (Record& r : records) {
        if (r.type == "SECTION") {
            const std::string* name = r.text(2);
            section = name ? *name : std::string();
            into = section == "ENTITIES" ? &model : nullptr;
            if (section == "HEADER") {
                for (std::size_t i = 0; i + 1 < r.groups.size(); ++i) {
                    if (r.groups[i].code == 9 && r.groups[i].value == "$INSUNITS" && r.groups[i + 1].code == 70) {
                        int units = 0;
                        const std::string& v = r.groups[i + 1].value;
                        std::from_chars(v.data(), v.data() + v.size(), units);
                        scale = unitsToMm(units);
                        result.unitSaid = units > 0;
                    }
                }
            }
            continue;
        }
        if (r.type == "ENDSEC") {
            section.clear();
            into = nullptr;
            polyline = nullptr;
            continue;
        }
        if (section == "BLOCKS") {
            if (r.type == "BLOCK") {
                const std::string* name = r.text(2);
                Block& block = blocks[name ? *name : std::string()];
                block.base = {r.number(10), r.number(20)};
                into = &block.entities;
                polyline = nullptr;
            } else if (r.type == "ENDBLK") {
                into = nullptr;
                polyline = nullptr;
            }
        }
        if (!into) {
            continue;
        }
        if (r.type == "VERTEX" && polyline) {
            polyline->vertices.push_back(std::move(r));
            continue;
        }
        if (r.type == "SEQEND") {
            polyline = nullptr;
            continue;
        }
        if (r.type == "BLOCK") {
            continue;
        }
        if (into == &model && r.integer(67) == 1) {
            continue; // on paper, not in the model
        }
        into->push_back(std::move(r));
        polyline = into->back().type == "POLYLINE" ? &into->back() : nullptr;
    }
    Sketch out = sketch;
    Builder builder(out, result, blocks);
    builder.entities(model, Transform{scale, 0, 0, scale, 0, 0}, 0);
    if (builder.tooMuch()) {
        result = {};
        result.error = "The DXF file places its blocks inside each other too many times to be read.";
        return result;
    }
    if (result.curves() > kMaxCurves) {
        result = {};
        result.error = "The DXF file has more than " + std::to_string(kMaxCurves) + " curves: too many for a sketch.";
        return result;
    }
    if (result.curves() == 0) {
        const LeftOut other = result.leftOut;
        result = {};
        result.leftOut = other;
        result.error = "The DXF file has no lines, arcs, circles or splines in its model" +
                       (other.empty() ? std::string(".") : ", only: " + other.text() + ".");
        return result;
    }
    // A thousandth of the drawing's unit, but nothing that can be seen: a drawing in metres has gaps
    // smaller than a millimetre that are meant.
    builder.join(std::min(1e-3 * scale, 0.0254));
    sketch = std::move(out);
    return result;
}

} // namespace bl::sketch
