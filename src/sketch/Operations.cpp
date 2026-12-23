#include "sketch/Operations.h"

#include "sketch/Spline.h"

#include "sketch/Solver.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace bl::sketch {

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kTwoPi = 2.0 * kPi;

double wrap(double a) { // into [0, 2 pi)
    a = std::fmod(a, kTwoPi);
    return a < 0.0 ? a + kTwoPi : a;
}

double angleOf(P2 d) { return std::atan2(d.y, d.x); }

// Size of the sketch, for tolerances that scale with it.
double scaleOf(const Sketch& s) {
    double lo[2] = {0.0, 0.0}, hi[2] = {0.0, 0.0};
    for (const Point& p : s.points()) {
        lo[0] = std::min(lo[0], p.x);
        lo[1] = std::min(lo[1], p.y);
        hi[0] = std::max(hi[0], p.x);
        hi[1] = std::max(hi[1], p.y);
    }
    for (const Curve& c : s.curves()) {
        if (c.type == CurveType::Circle) {
            hi[0] = std::max(hi[0], pointOf(s, c.center).x + c.radius);
            hi[1] = std::max(hi[1], pointOf(s, c.center).y + c.radius);
        }
    }
    return std::max(1.0, std::hypot(hi[0] - lo[0], hi[1] - lo[1]));
}

double tolerance(const Sketch& s) { return 1e-7 * scaleOf(s); }

// The infinite line or full circle a curve lies on.
struct Carrier {
    bool line = true;
    P2 a, b; // two points on the line
    P2 c;    // circle centre
    double r = 0.0;
};

Carrier carrierOf(const Sketch& s, const Curve& k) {
    Carrier g;
    if (k.type == CurveType::Line) {
        g.a = pointOf(s, k.p1);
        g.b = pointOf(s, k.p2);
    } else {
        g.line = false;
        g.c = centerOf(s, k);
        g.r = radiusOf(s, k);
    }
    return g;
}

std::vector<P2> meet(const Carrier& g, const Carrier& h, double tol) {
    if (g.line && h.line) {
        const P2 r = g.b - g.a, w = h.b - h.a;
        const double den = cross(r, w);
        if (std::abs(den) < 1e-12 * std::max(1e-300, length(r) * length(w))) {
            return {};
        }
        return {g.a + r * (cross(h.a - g.a, w) / den)};
    }
    if (!g.line && h.line) {
        return meet(h, g, tol);
    }
    if (g.line) { // line and circle
        const P2 u = normalized(g.b - g.a);
        const P2 foot = g.a + u * dot(h.c - g.a, u);
        const double d = length(h.c - foot);
        if (d > h.r + tol) {
            return {};
        }
        if (d > h.r - tol) {
            return {foot + normalized(foot - h.c) * (h.r - d)}; // touching
        }
        const double half = std::sqrt(h.r * h.r - d * d);
        return {foot - u * half, foot + u * half};
    }
    // two circles
    const P2 dc = h.c - g.c;
    const double d = length(dc);
    if (d < tol || d > g.r + h.r + tol || d < std::abs(g.r - h.r) - tol) {
        return {};
    }
    const double along = (g.r * g.r - h.r * h.r + d * d) / (2.0 * d);
    const double h2 = g.r * g.r - along * along;
    const P2 u = dc * (1.0 / d);
    const P2 base = g.c + u * along;
    if (h2 <= tol * tol) {
        return {base};
    }
    const double off = std::sqrt(h2);
    return {base - perpendicular(u) * off, base + perpendicular(u) * off};
}

// Is a point on the carrier also within the curve's extent?
bool within(const Sketch& s, const Curve& k, P2 p, double tol) {
    switch (k.type) {
    case CurveType::Line: {
        const P2 a = pointOf(s, k.p1), b = pointOf(s, k.p2);
        const double len = std::max(1e-300, length(b - a));
        const double t = dot(p - a, b - a) / (len * len);
        return t >= -tol / len && t <= 1.0 + tol / len;
    }
    case CurveType::Arc: {
        const double r = std::max(1e-300, radiusOf(s, k));
        const double t = parameterOf(s, k, p);
        return t <= arcSweep(s, k) + tol / r || t >= kTwoPi - tol / r;
    }
    case CurveType::Circle: return true;
    case CurveType::Spline:
    case CurveType::Ellipse:
    case CurveType::Conic: return distanceToCurve(s, k, p) <= tol;
    }
    return false;
}

// An arc parameter just below 2 pi is really its start.
double normalizeArc(const Sketch& s, const Curve& k, double t) {
    if (k.type == CurveType::Arc && t > 0.5 * (arcSweep(s, k) + kTwoPi)) {
        return t - kTwoPi;
    }
    return t;
}

// intersections() with the sketch's tolerance worked out already: callers that test many pairs
// work it out once, as it looks at the whole sketch.
std::vector<P2> splineMeetings(const Sketch& s, const Curve& a, const Curve& b, bool unboundedA, double tol);

std::vector<P2> meetingPoints(const Sketch& s, const Curve& a, const Curve& b, bool unboundedA, double tol) {
    if (isFreeform(a) || isFreeform(b)) {
        return splineMeetings(s, a, b, unboundedA, tol);
    }
    std::vector<P2> out;
    for (const P2& p : meet(carrierOf(s, a), carrierOf(s, b), tol)) {
        if (within(s, b, p, tol) && (unboundedA || within(s, a, p, tol))) {
            if (std::none_of(out.begin(), out.end(), [&](const P2& q) { return length(q - p) < tol; })) {
                out.push_back(p);
            }
        }
    }
    return out;
}

// A box around a curve (an arc's whole circle), grown by `pad`. Curves whose boxes miss each other
// cannot meet, which spares most pairs in a large sketch the exact test.
struct Box {
    P2 lo, hi;
    bool overlaps(const Box& o) const { return lo.x <= o.hi.x && o.lo.x <= hi.x && lo.y <= o.hi.y && o.lo.y <= hi.y; }
    bool contains(P2 p) const { return lo.x <= p.x && p.x <= hi.x && lo.y <= p.y && p.y <= hi.y; }
};

Box boxOf(const std::vector<P2>& polygon) {
    Box b{{1e300, 1e300}, {-1e300, -1e300}};
    for (const P2& p : polygon) {
        b.lo = {std::min(b.lo.x, p.x), std::min(b.lo.y, p.y)};
        b.hi = {std::max(b.hi.x, p.x), std::max(b.hi.y, p.y)};
    }
    return b;
}

Box boxOf(const Sketch& s, const Curve& k, double pad) {
    if (isFreeform(k)) { // the curve lies inside its control polygon (weights are positive)
        Box b = boxOf(splineOf(s, k)->poles);
        return {{b.lo.x - pad, b.lo.y - pad}, {b.hi.x + pad, b.hi.y + pad}};
    }
    if (k.type == CurveType::Line) {
        const P2 a = pointOf(s, k.p1), b = pointOf(s, k.p2);
        return {{std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad}, {std::max(a.x, b.x) + pad, std::max(a.y, b.y) + pad}};
    }
    const P2 c = centerOf(s, k);
    const double r = radiusOf(s, k) + pad;
    return {{c.x - r, c.y - r}, {c.x + r, c.y + r}};
}

// Boxes of every curve of the sketch, in the order of s.curves().
std::vector<Box> boxesOf(const Sketch& s, double tol) {
    std::vector<Box> out;
    out.reserve(s.curves().size());
    for (const Curve& k : s.curves()) {
        out.push_back(boxOf(s, k, 10.0 * tol));
    }
    return out;
}

struct Crossing {
    double t = 0.0;
    P2 at;
    Id other = 0;
};

// Where other curves cross `k`, by parameter along `k`.
std::vector<Crossing> crossingsOn(const Sketch& s, const Curve& k, double tol) {
    std::vector<Crossing> out;
    for (const Curve& o : s.curves()) {
        if (o.id == k.id) {
            continue;
        }
        for (const P2& p : meetingPoints(s, k, o, false, tol)) {
            out.push_back({normalizeArc(s, k, parameterOf(s, k, p)), p, o.id});
        }
    }
    std::sort(out.begin(), out.end(), [](const Crossing& a, const Crossing& b) { return a.t < b.t; });
    return out;
}

void movePoint(Sketch& s, Id id, P2 to) {
    if (Point* p = s.point(id)) {
        p->x = to.x;
        p->y = to.y;
    }
}

// Every constraint that refers to `from` refers to `to` instead.
void retarget(Sketch& s, Id from, Id to) {
    for (Constraint& c : s.constraints()) {
        std::replace(c.refs.begin(), c.refs.end(), from, to);
    }
}

template <typename Pred>
void dropConstraints(Sketch& s, Pred pred) {
    std::vector<Id> ids;
    for (const Constraint& c : s.constraints()) {
        if (pred(c)) {
            ids.push_back(c.id);
        }
    }
    for (Id id : ids) {
        s.remove(id);
    }
}

bool refersTo(const Constraint& c, Id id) { return std::find(c.refs.begin(), c.refs.end(), id) != c.refs.end(); }

// A point is about to move: the relations that held it where it was no longer apply.
void detachPoint(Sketch& s, Id point) {
    dropConstraints(s, [point](const Constraint& c) { return refersTo(c, point); });
}

// A curve's ends are about to change: drop what fixed its length (or its whole position).
void dropExtentConstraints(Sketch& s, Id curve) {
    const Curve* k = s.curve(curve);
    const bool line = k && k->type == CurveType::Line;
    dropConstraints(s, [&](const Constraint& c) {
        if (c.type == ConstraintType::Fix && refersTo(c, curve)) {
            return true;
        }
        if (!line) {
            return false;
        }
        return (c.type == ConstraintType::Distance && c.refs.size() == 1 && c.refs[0] == curve) ||
               (c.type == ConstraintType::Midpoint && refersTo(c, curve)) ||
               (c.type == ConstraintType::Equal && refersTo(c, curve));
    });
}

Id otherEnd(const Curve& k, Id end) { return end == k.p1 ? k.p2 : k.p1; }

P2 reflect(P2 p, P2 a, P2 b) {
    const P2 u = normalized(b - a);
    const P2 foot = a + u * dot(p - a, u);
    return foot * 2.0 - p;
}

double polygonArea(const std::vector<P2>& poly) {
    double a = 0.0;
    for (size_t i = 0; i < poly.size(); ++i) {
        a += cross(poly[i], poly[(i + 1) % poly.size()]);
    }
    return 0.5 * a;
}

// Drops the points of a sampled curve that lie within a 10000th of its size of the chord between
// the points kept either side (Douglas-Peucker), keeping both ends. Straight runs of a spline, such
// as the sides of letters, come down to their ends.
std::vector<P2> withoutStraightRuns(const std::vector<P2>& pts) {
    if (pts.size() < 3) {
        return pts;
    }
    P2 lo = pts.front(), hi = pts.front();
    for (const P2& p : pts) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    const double tol = 1e-4 * std::max(hi.x - lo.x, hi.y - lo.y);
    std::vector<bool> keep(pts.size(), false);
    keep.front() = keep.back() = true;
    std::vector<std::pair<size_t, size_t>> todo{{0, pts.size() - 1}};
    while (!todo.empty()) {
        const auto [a, b] = todo.back();
        todo.pop_back();
        const P2 d = pts[b] - pts[a];
        const double len = length(d);
        double worst = 0.0;
        size_t pick = 0;
        for (size_t i = a + 1; i < b; ++i) {
            const double off = len > 0.0 ? std::abs(cross(d, pts[i] - pts[a])) / len : length(pts[i] - pts[a]);
            if (off > worst) {
                worst = off;
                pick = i;
            }
        }
        if (worst > tol) {
            keep[pick] = true;
            todo.push_back({a, pick});
            todo.push_back({pick, b});
        }
    }
    std::vector<P2> out;
    for (size_t i = 0; i < pts.size(); ++i) {
        if (keep[i]) {
            out.push_back(pts[i]);
        }
    }
    return out;
}

// Where a freeform curve crosses itself: both parameters of each crossing.
std::vector<double> selfCrossings(const Sketch& s, const Curve& k, double tol) {
    std::vector<double> out;
    if (!isFreeform(k)) {
        return out;
    }
    const auto b = splineOf(s, k);
    const double end = b->last(), start = b->first();
    const int n = std::clamp(static_cast<int>(16 * b->poles.size()), 64, 800);
    std::vector<P2> at(static_cast<size_t>(n) + 1);
    for (int i = 0; i <= n; ++i) {
        at[static_cast<size_t>(i)] = b->at(i == n ? end : start + (end - start) * i / n);
    }
    const bool closed = length(at.front() - at.back()) <= tol;
    const double step = (end - start) / n;
    for (int i = 0; i < n; ++i) {
        const P2 a0 = at[static_cast<size_t>(i)], a1 = at[static_cast<size_t>(i) + 1];
        const double x0 = std::min(a0.x, a1.x), x1 = std::max(a0.x, a1.x), y0 = std::min(a0.y, a1.y), y1 = std::max(a0.y, a1.y);
        for (int j = i + 2; j < n; ++j) {
            const P2 b0 = at[static_cast<size_t>(j)], b1 = at[static_cast<size_t>(j) + 1];
            if (std::min(b0.x, b1.x) > x1 || std::max(b0.x, b1.x) < x0 || std::min(b0.y, b1.y) > y1 || std::max(b0.y, b1.y) < y0 ||
                (closed && i == 0 && j == n - 1)) {
                continue;
            }
            const P2 u = a1 - a0, v = b1 - b0;
            const double d = cross(u, v);
            if (std::abs(d) < 1e-14) {
                continue;
            }
            const double p = cross(b0 - a0, v) / d, q = cross(b0 - a0, u) / d;
            if (p < 0.0 || p >= 1.0 || q < 0.0 || q >= 1.0) {
                continue;
            }
            // From the polygon onto the curve.
            double t = start + (i + p) * step, w = start + (j + q) * step;
            for (int round = 0; round < 12; ++round) {
                const P2 off = b->at(t) - b->at(w);
                if (length(off) < 1e-12) {
                    break;
                }
                const double h = step * 1e-4;
                const P2 dt = (b->at(std::min(t + h, end)) - b->at(std::max(t - h, start))) * (1.0 / (std::min(t + h, end) - std::max(t - h, start)));
                const P2 dw = (b->at(std::min(w + h, end)) - b->at(std::max(w - h, start))) * (1.0 / (std::min(w + h, end) - std::max(w - h, start)));
                const double det = cross(dt, dw);
                if (std::abs(det) < 1e-14) {
                    break;
                }
                t = std::clamp(t - cross(off, dw) / det, start, end);
                w = std::clamp(w - cross(off, dt) / det, start, end);
            }
            if (length(b->at(t) - b->at(w)) <= tol && std::abs(t - w) > step) {
                out.push_back(t - start);
                out.push_back(w - start);
            }
        }
    }
    return out;
}

// Points along a piece of a curve from t0 to t1 (either direction), ending at t1. Arcs are sampled
// at most 0.05 rad apart, splines at most 1/40 of a knot span apart less their straight runs. A
// piece is sampled from its lower parameter up whichever way it is walked, so the two walks of a
// curve between two loops (or both sides of a bridge in one loop) give the same points.
std::vector<P2> piecePoints(const Sketch& s, const Curve& k, double t0, double t1) {
    if (k.type == CurveType::Line) {
        return {pointAt(s, k, t0), pointAt(s, k, t1)};
    }
    const double lo = std::min(t0, t1), hi = std::max(t0, t1);
    std::vector<P2> out;
    if (isFreeform(k)) {
        const auto b = splineOf(s, k);
        const int n = std::max(2, static_cast<int>(std::ceil((hi - lo) / b->polygonStep())));
        out.reserve(static_cast<size_t>(n) + 1);
        for (int i = 0; i <= n; ++i) {
            out.push_back(b->at(i == n ? hi : lo + (hi - lo) * i / n));
        }
        out = withoutStraightRuns(out);
    } else {
        const int n = std::max(2, static_cast<int>(std::ceil((hi - lo) / 0.05)));
        out.reserve(static_cast<size_t>(n) + 1);
        for (int i = 0; i <= n; ++i) {
            out.push_back(pointAt(s, k, i == n ? hi : lo + (hi - lo) * i / n));
        }
    }
    if (t0 > t1) {
        std::reverse(out.begin(), out.end());
    }
    return out;
}

// The direction a piece sets off in: that of a point a little way along, so tangent curves still sort apart.
double leavingAngle(const Sketch& s, const Piece& p) {
    const Curve& k = *s.curve(p.curve);
    const P2 from = pointAt(s, k, p.t0);
    const double span = std::abs(p.t1 - p.t0);
    const double step = k.type == CurveType::Line ? 0.25 : std::min(0.05, 0.25 * span) / span;
    return angleOf(pointAt(s, k, p.t0 + (p.t1 - p.t0) * step) - from);
}

Piece turned(Piece p) {
    std::swap(p.t0, p.t1);
    std::swap(p.start, p.end);
    return p;
}

// How often a closed polygon goes round a point, counter-clockwise.
int windingNumber(P2 p, const std::vector<P2>& poly) {
    int turns = 0;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const P2 a = poly[j], b = poly[i];
        if ((a.y <= p.y) != (b.y <= p.y)) {
            const double side = cross(b - a, p - a);
            turns += b.y > a.y ? (side > 0.0 ? 1 : 0) : (side < 0.0 ? -1 : 0);
        }
    }
    return turns;
}

// The points of a sketch closer than `reach` as one, found by their cells of a grid.
class Nodes {
public:
    explicit Nodes(double reach) : m_reach(reach) {}
    int at(P2 p) {
        const auto cx = static_cast<std::int64_t>(std::floor(p.x / (2 * m_reach))), cy = static_cast<std::int64_t>(std::floor(p.y / (2 * m_reach)));
        for (std::int64_t x = cx - 1; x <= cx + 1; ++x) {
            for (std::int64_t y = cy - 1; y <= cy + 1; ++y) {
                if (const auto it = m_cells.find(key(x, y)); it != m_cells.end()) {
                    for (const int i : it->second) {
                        if (length(m_points[static_cast<size_t>(i)] - p) < m_reach) {
                            return i;
                        }
                    }
                }
            }
        }
        m_points.push_back(p);
        m_cells[key(cx, cy)].push_back(static_cast<int>(m_points.size()) - 1);
        return static_cast<int>(m_points.size()) - 1;
    }
    const std::vector<P2>& points() const { return m_points; }

private:
    static std::uint64_t key(std::int64_t x, std::int64_t y) {
        return static_cast<std::uint64_t>(x) * 0x9E3779B97F4A7C15ull ^ static_cast<std::uint64_t>(y);
    }
    double m_reach;
    std::vector<P2> m_points;
    std::unordered_map<std::uint64_t, std::vector<int>> m_cells;
};

// A point inside a region, off the middle of a side of it by one of `steps` (parts of its size), the first
// that finds one.
std::optional<P2> pointInside(const Region& r, std::initializer_list<double> steps) {
    const std::vector<P2>& poly = r.outer.polygon;
    double extent = 0.0;
    for (const P2& p : poly) {
        extent = std::max({extent, std::abs(p.x - poly.front().x), std::abs(p.y - poly.front().y)});
    }
    for (const double eps : steps) {
        const double step = std::max(extent, 1.0) * eps;
        for (size_t i = 0; i < poly.size(); ++i) {
            const P2 a = poly[i], b = poly[(i + 1) % poly.size()];
            const P2 d = b - a;
            const double len = length(d);
            if (len < 1e-12) {
                continue;
            }
            const P2 inward{-d.y / len, d.x / len}; // left of a counter-clockwise outline
            const P2 p = (a + b) * 0.5 + inward * step;
            if (regionContains(r, p)) {
                return p;
            }
        }
    }
    return std::nullopt;
}

// The closed outlines of a sketch: closed curves, and chains of curves that join end to end. Where more than
// two ends meet (outlines with a corner in common), a chain goes on with the one end it is joined to by a
// relation, or stops there. The contours of a text belong together: they run one way round its letters and the other way
// round the holes in them.
struct Outline {
    std::vector<Id> curves;
    std::vector<P2> polygon;
    Id text = 0;
};
std::vector<Outline> closedOutlines(const Sketch& s, double tol) {
    std::map<Id, Id> textOfCurve;
    for (const Text& t : s.texts()) {
        for (const Id c : t.curves) {
            textOfCurve[c] = t.id;
        }
    }
    std::vector<Outline> out;
    Nodes nodes(tol * 10.0);
    struct Ends {
        const Curve* curve;
        int from, to;
        bool used = false;
    };
    std::vector<Ends> open;
    for (const Curve& k : s.curves()) {
        if (k.construction) {
            continue;
        }
        const double end = parameterEnd(s, k);
        if (!hasEnds(k)) {
            const auto text = textOfCurve.find(k.id);
            out.push_back({{k.id}, piecePoints(s, k, 0.0, end), text == textOfCurve.end() ? 0 : text->second});
            out.back().polygon.pop_back();
        } else {
            open.push_back({&k, nodes.at(pointAt(s, k, 0.0)), nodes.at(pointAt(s, k, end))});
        }
    }
    std::vector<std::vector<size_t>> at(nodes.points().size());
    for (size_t i = 0; i < open.size(); ++i) {
        at[static_cast<size_t>(open[i].from)].push_back(i);
        at[static_cast<size_t>(open[i].to)].push_back(i);
    }
    // Points held together by relations go by one of them.
    std::map<Id, Id> with;
    const auto rootOf = [&with](Id p) {
        for (auto it = with.find(p); it != with.end(); it = with.find(p)) {
            p = it->second;
        }
        return p;
    };
    if (std::any_of(at.begin(), at.end(), [](const auto& ends) { return ends.size() > 2; })) {
        for (const Constraint& c : s.constraints()) {
            if (c.type == ConstraintType::Coincident && c.refs.size() == 2 && s.point(c.refs[0]) && s.point(c.refs[1])) {
                if (const Id a = rootOf(c.refs[0]), b = rootOf(c.refs[1]); a != b) {
                    with[a] = b;
                }
            }
        }
    }
    // The curve that goes on from where curve `i` ends at `node`: open.size() if that is not clear.
    const auto nextAt = [&](size_t i, int node, bool atStart) {
        const auto& here = at[static_cast<size_t>(node)];
        if (here.size() == 2) {
            return here[0] == i ? here[1] : here[0];
        }
        const Id end = rootOf(atStart ? open[i].curve->p1 : open[i].curve->p2);
        size_t next = open.size();
        for (const size_t k : here) {
            if (k != i && (rootOf(open[k].curve->p1) == end || rootOf(open[k].curve->p2) == end)) {
                if (next != open.size()) {
                    return open.size();
                }
                next = k;
            }
        }
        return next;
    };
    for (size_t first = 0; first < open.size(); ++first) {
        if (open[first].used) {
            continue;
        }
        Outline o;
        size_t i = first;
        int node = open[first].from;
        bool closed = false;
        for (;;) {
            Ends& e = open[i];
            e.used = true;
            const bool back = e.from != node;
            const double end = parameterEnd(s, *e.curve);
            const std::vector<P2> pts = piecePoints(s, *e.curve, back ? end : 0.0, back ? 0.0 : end);
            o.curves.push_back(e.curve->id);
            o.polygon.insert(o.polygon.end(), pts.begin(), pts.end() - 1);
            node = back ? e.from : e.to;
            const size_t next = nextAt(i, node, back);
            if (node == open[first].from && (next == first || i == first)) {
                closed = i != first || at[static_cast<size_t>(node)].size() == 2;
                break;
            }
            if (next == open.size() || open[next].used) {
                break;
            }
            i = next;
        }
        if (closed) {
            out.push_back(std::move(o));
        }
    }
    return out;
}

} // namespace

// --- Intersections -------------------------------------------------------------------------------

double parameterOf(const Sketch& s, const Curve& c, P2 p) {
    switch (c.type) {
    case CurveType::Line: {
        const P2 a = pointOf(s, c.p1), d = pointOf(s, c.p2) - a;
        const double len2 = dot(d, d);
        return len2 > 1e-300 ? dot(p - a, d) / len2 : 0.0;
    }
    case CurveType::Arc: return wrap(angleOf(p - centerOf(s, c)) - arcStart(s, c));
    case CurveType::Circle: return wrap(angleOf(p - centerOf(s, c)));
    case CurveType::Spline:
    case CurveType::Ellipse:
    case CurveType::Conic: return splineOf(s, c)->closest(p);
    }
    return 0.0;
}

P2 pointAt(const Sketch& s, const Curve& c, double t) {
    switch (c.type) {
    case CurveType::Line: {
        const P2 a = pointOf(s, c.p1);
        return a + (pointOf(s, c.p2) - a) * t;
    }
    case CurveType::Arc:
    case CurveType::Circle: {
        const double angle = (c.type == CurveType::Arc ? arcStart(s, c) : 0.0) + t;
        return centerOf(s, c) + P2{std::cos(angle), std::sin(angle)} * radiusOf(s, c);
    }
    case CurveType::Spline:
    case CurveType::Ellipse:
    case CurveType::Conic: return splineOf(s, c)->at(t);
    }
    return {};
}

double parameterEnd(const Sketch& s, const Curve& c) {
    switch (c.type) {
    case CurveType::Line: return 1.0;
    case CurveType::Arc: return arcSweep(s, c);
    case CurveType::Circle: return kTwoPi;
    case CurveType::Spline:
    case CurveType::Ellipse:
    case CurveType::Conic: {
        const auto b = splineOf(s, c);
        return b->last() - b->first();
    }
    }
    return 0.0;
}

namespace {

// Direction of travel along a curve at parameter t (not normalised).
P2 tangentAt(const Sketch& s, const Curve& k, double t) {
    if (isFreeform(k)) {
        return splineOf(s, k)->derivative(t);
    }
    if (k.type == CurveType::Line) {
        return pointOf(s, k.p2) - pointOf(s, k.p1);
    }
    const double angle = (k.type == CurveType::Arc ? arcStart(s, k) : 0.0) + t;
    return P2{-std::sin(angle), std::cos(angle)} * radiusOf(s, k);
}

// A curve as a polyline with the parameter at each point. `unbounded`: a line reaching far beyond
// its ends, an arc all round its circle.
struct Polyline {
    std::vector<P2> pts;
    std::vector<double> ts;
};

Polyline polylineOf(const Sketch& s, const Curve& k, bool unbounded) {
    Polyline out;
    if (isFreeform(k)) {
        splineOf(s, k)->sample(16, out.pts, &out.ts, 64);
    } else if (k.type == CurveType::Line) {
        const double reach = unbounded ? 1e4 * scaleOf(s) / std::max(1e-300, length(pointOf(s, k.p2) - pointOf(s, k.p1))) : 0.0;
        out.ts = {-reach, 1.0 + reach};
        out.pts = {pointAt(s, k, out.ts[0]), pointAt(s, k, out.ts[1])};
    } else {
        const double end = unbounded ? kTwoPi : parameterEnd(s, k);
        const int n = std::max(4, static_cast<int>(std::ceil(end / 0.05)));
        for (int i = 0; i <= n; ++i) {
            out.ts.push_back(end * i / n);
            out.pts.push_back(pointAt(s, k, out.ts.back()));
        }
    }
    return out;
}

// Where two curves meet when one of them is a spline: the crossings of their polylines, refined
// on the curves themselves by Newton's method, and the ends of each that lie on the other.
std::vector<P2> splineMeetings(const Sketch& s, const Curve& a, const Curve& b, bool unboundedA, double tol) {
    std::vector<P2> out;
    auto keep = [&](P2 p) {
        if (std::none_of(out.begin(), out.end(), [&](const P2& q) { return length(q - p) < tol; })) {
            out.push_back(p);
        }
    };
    const bool lineA = a.type == CurveType::Line && unboundedA;
    const bool roundA = a.type == CurveType::Arc && unboundedA;
    const double endA = parameterEnd(s, a), endB = parameterEnd(s, b);
    auto distanceToA = [&](P2 p) {
        if (lineA) {
            const P2 o = pointOf(s, a.p1);
            return std::abs(cross(p - o, normalized(pointOf(s, a.p2) - o)));
        }
        if (roundA) {
            return std::abs(length(p - centerOf(s, a)) - radiusOf(s, a));
        }
        return distanceToCurve(s, a, p);
    };
    const Polyline pa = polylineOf(s, a, unboundedA), pb = polylineOf(s, b, false);
    for (size_t i = 0; i + 1 < pa.pts.size(); ++i) {
        const P2 p = pa.pts[i], r = pa.pts[i + 1] - p;
        const P2 p2 = pa.pts[i + 1];
        const Box ba{{std::min(p.x, p2.x) - tol, std::min(p.y, p2.y) - tol}, {std::max(p.x, p2.x) + tol, std::max(p.y, p2.y) + tol}};
        for (size_t j = 0; j + 1 < pb.pts.size(); ++j) {
            const P2 q = pb.pts[j], q2 = pb.pts[j + 1];
            if (!ba.overlaps({{std::min(q.x, q2.x), std::min(q.y, q2.y)}, {std::max(q.x, q2.x), std::max(q.y, q2.y)}})) {
                continue;
            }
            const P2 w = q2 - q;
            const double den = cross(r, w);
            if (std::abs(den) <= 1e-8 * length(r) * length(w)) {
                continue; // along each other: they cross nowhere, or anywhere
            }
            const double u = cross(q - p, w) / den, v = cross(q - p, r) / den;
            if (u < -1e-9 || u > 1.0 + 1e-9 || v < -1e-9 || v > 1.0 + 1e-9) {
                continue;
            }
            // Newton on A(ta) = B(tb) from the polyline crossing.
            double ta = pa.ts[i] + (pa.ts[i + 1] - pa.ts[i]) * u;
            double tb = pb.ts[j] + (pb.ts[j + 1] - pb.ts[j]) * v;
            for (int iter = 0; iter < 30; ++iter) {
                const P2 f = pointAt(s, a, ta) - pointAt(s, b, tb);
                if (length(f) < 1e-3 * tol) {
                    break;
                }
                const P2 da = tangentAt(s, a, ta), db = tangentAt(s, b, tb) * -1.0;
                const double d = cross(da, db);
                if (std::abs(d) < 1e-300) {
                    break;
                }
                ta -= cross(f, db) / d;
                tb -= cross(da, f) / d;
                if (!unboundedA) {
                    ta = std::clamp(ta, a.type == CurveType::Circle ? -kTwoPi : 0.0, a.type == CurveType::Circle ? 2.0 * kTwoPi : endA);
                }
                tb = std::clamp(tb, b.type == CurveType::Circle ? -kTwoPi : 0.0, b.type == CurveType::Circle ? 2.0 * kTwoPi : endB);
            }
            const P2 x = pointAt(s, a, ta), y = pointAt(s, b, tb);
            if (length(x - y) < tol) {
                keep((x + y) * 0.5);
            }
        }
    }
    // Ends lying on the other curve (touching, or meeting end to end).
    if (hasEnds(b)) {
        for (Id e : {b.p1, b.p2}) {
            if (distanceToA(pointOf(s, e)) < tol) {
                keep(pointOf(s, e));
            }
        }
    }
    if (hasEnds(a) && !unboundedA) {
        for (Id e : {a.p1, a.p2}) {
            if (distanceToCurve(s, b, pointOf(s, e)) < tol) {
                keep(pointOf(s, e));
            }
        }
    }
    return out;
}

} // namespace

std::vector<P2> intersections(const Sketch& s, const Curve& a, const Curve& b, bool unboundedA) {
    return meetingPoints(s, a, b, unboundedA, tolerance(s));
}

// --- Trim and extend -----------------------------------------------------------------------------

namespace {

// Trim of a conic: what is kept is a conic again (any piece of one is), with an apex and a rho of
// its own, worked out by blossoming the curve's homogeneous form. The curve keeps its id and the
// part from its start; cutting out the middle makes a second conic for the rest.
bool trimConic(Sketch& s, const Curve& c, const std::vector<Crossing>& cuts, double tp) {
    const Crossing* lo = nullptr;
    const Crossing* hi = nullptr;
    for (const Crossing& x : cuts) {
        if (x.t < tp) {
            lo = &x;
        } else if (!hi) {
            hi = &x;
        }
    }
    if (!lo && !hi) {
        return s.remove(c.id);
    }
    const P2 q0 = pointOf(s, c.p1), q1 = pointOf(s, c.points[0]), q2 = pointOf(s, c.p2);
    const double w = c.rho / (1.0 - c.rho);
    auto piece = [&](double t0, double t1, P2& apex, double& rho) {
        auto blossom = [&](double a, double b) {
            const double k0 = (1 - a) * (1 - b), k1 = ((1 - a) * b + a * (1 - b)) * w, k2 = a * b;
            return std::pair{q0 * k0 + q1 * k1 + q2 * k2, k0 + k1 + k2};
        };
        const auto [middle, wm] = blossom(t0, t1);
        apex = middle * (1.0 / wm);
        const double wn = wm / std::sqrt(blossom(t0, t0).second * blossom(t1, t1).second);
        rho = wn / (1.0 + wn);
    };
    P2 apex;
    double rho = 0.5;
    if (!lo || !hi) {
        const bool keepStart = lo != nullptr; // [0, lo] stays, or [hi, 1]
        const Crossing x = keepStart ? *lo : *hi;
        piece(keepStart ? 0.0 : x.t, keepStart ? x.t : 1.0, apex, rho);
        const Id moving = keepStart ? c.p2 : c.p1;
        detachPoint(s, moving);
        detachPoint(s, c.points[0]);
        dropExtentConstraints(s, c.id);
        movePoint(s, moving, x.at);
        movePoint(s, c.points[0], apex);
        s.curve(c.id)->rho = rho;
        s.addRelation(ConstraintType::PointOnCurve, {moving, x.other});
        return true;
    }
    const Crossing a = *lo, b = *hi;
    P2 restApex;
    double restRho = 0.5;
    piece(0.0, a.t, apex, rho);
    piece(b.t, 1.0, restApex, restRho);
    detachPoint(s, c.points[0]);
    dropExtentConstraints(s, c.id);
    const Id rest = s.addConic(b.at, restApex, q2, restRho);
    if (!rest) {
        return false;
    }
    const Curve n = *s.curve(rest);
    s.curve(rest)->construction = c.construction;
    retarget(s, c.p2, n.p2);
    movePoint(s, c.p2, a.at);
    movePoint(s, c.points[0], apex);
    s.curve(c.id)->rho = rho;
    s.addRelation(ConstraintType::PointOnCurve, {c.p2, a.other});
    s.addRelation(ConstraintType::PointOnCurve, {n.p1, b.other});
    return true;
}

// Trim of a spline: what is kept becomes control splines that are exactly the parts of the old
// curve (its knots inserted where it was cut). The first part keeps the curve's id; a kept end
// keeps its relations, and relations on the curve stay with the part they still apply to.
bool trimSpline(Sketch& s, const Curve& c, const std::vector<Crossing>& cuts, double tp, double tol) {
    const BSpline b = *splineOf(s, c);
    const double end = b.last();
    struct Part {
        double t0 = 0.0, t1 = 0.0;
        Id startOther = 0, endOther = 0; // curves the new ends lie on
        bool keepsStart = false, keepsEnd = false;
    };
    std::vector<Part> parts;
    if (!hasEnds(c)) {
        if (cuts.size() < 2) {
            return s.remove(c.id);
        }
        const auto after = std::find_if(cuts.begin(), cuts.end(), [tp](const Crossing& x) { return x.t > tp; });
        const Crossing hi = after == cuts.end() ? cuts.front() : *after;
        const Crossing lo = after == cuts.begin() ? cuts.back() : *(after == cuts.end() ? cuts.end() - 1 : after - 1);
        parts.push_back({hi.t, lo.t <= hi.t ? lo.t + end : lo.t, hi.other, lo.other});
    } else {
        const Crossing* lo = nullptr;
        const Crossing* hi = nullptr;
        for (const Crossing& x : cuts) {
            if (x.t < tp) {
                lo = &x;
            } else if (!hi) {
                hi = &x;
            }
        }
        if (!lo && !hi) {
            return s.remove(c.id);
        }
        if (lo) {
            parts.push_back({0.0, lo->t, 0, lo->other, true, false});
        }
        if (hi) {
            parts.push_back({hi->t, end, hi->other, 0, false, true});
        }
    }
    // Where each relation on the curve itself applies: an On Curve point, a tangent end.
    std::vector<std::pair<Id, P2>> placed;
    std::vector<Id> dropped;
    for (const Constraint& k : s.constraints()) {
        if (!refersTo(k, c.id)) {
            continue;
        }
        const Curve* other = k.refs.size() == 2 ? s.curve(k.refs[0] == c.id ? k.refs[1] : k.refs[0]) : nullptr;
        if (k.type == ConstraintType::PointOnCurve && k.refs.size() == 2 && s.point(k.refs[0])) {
            placed.emplace_back(k.id, pointOf(s, k.refs[0]));
        } else if (k.type == ConstraintType::Tangent && other && hasEnds(c)) {
            const P2 a = pointOf(s, c.p1), e = pointOf(s, c.p2);
            placed.emplace_back(k.id, distanceToCurve(s, *other, a) <= distanceToCurve(s, *other, e) ? a : e);
        } else {
            dropped.push_back(k.id);
        }
    }
    for (Id k : dropped) {
        s.remove(k);
    }

    const std::vector<Id> oldPoints = pointsOf(c);
    std::vector<Id> pieces;
    for (size_t i = 0; i < parts.size(); ++i) {
        const Part& part = parts[i];
        const BSpline seg = segment(b, part.t0, part.t1);
        Id id = c.id;
        if (i == 0) {
            std::vector<Id> ids;
            for (const P2& p : seg.poles) {
                ids.push_back(s.addPoint(p.x, p.y));
                s.point(ids.back())->owner = c.id;
            }
            Curve* k = s.curve(c.id);
            k->points = ids;
            k->p1 = ids.front();
            k->p2 = ids.back();
            k->fit = false;
            k->closed = false;
            k->degree = seg.degree;
            k->knots = seg.knots;
            k->startHandle = k->endHandle = 0;
        } else {
            id = s.addSpline(seg.poles, false, seg.degree);
            s.curve(id)->knots = seg.knots;
            s.curve(id)->construction = c.construction;
        }
        const Curve& k = *s.curve(id);
        if (part.keepsStart) {
            retarget(s, c.p1, k.p1);
        }
        if (part.keepsEnd) {
            retarget(s, c.p2, k.p2);
        }
        pieces.push_back(id);
    }
    for (Id p : oldPoints) {
        if (Point* q = s.point(p)) {
            q->owner = 0;
            s.remove(p);
        }
    }
    for (const auto& [constraint, at] : placed) {
        Id best = 0;
        double bestD = 10.0 * tol;
        for (Id piece : pieces) {
            const double d = distanceToCurve(s, *s.curve(piece), at);
            if (d <= bestD) {
                bestD = d;
                best = piece;
            }
        }
        if (Constraint* k = s.constraint(constraint); k && best) {
            std::replace(k->refs.begin(), k->refs.end(), c.id, best);
        } else {
            s.remove(constraint);
        }
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        const Curve& k = *s.curve(pieces[i]);
        if (parts[i].startOther) {
            s.addRelation(ConstraintType::PointOnCurve, {k.p1, parts[i].startOther});
        }
        if (parts[i].endOther) {
            s.addRelation(ConstraintType::PointOnCurve, {k.p2, parts[i].endOther});
        }
    }
    return true;
}

} // namespace

bool trim(Sketch& s, Id id, P2 pick) {
    const Curve* found = s.curve(id);
    if (!found || found->text || s.copyOf(id)) { // a letter is the font's, a copy its seed's: whole
        return false;
    }
    const Curve c = *found;
    const double tol = tolerance(s);
    const double end = parameterEnd(s, c);
    const double tp = normalizeArc(s, c, parameterOf(s, c, pick));
    // Distinct crossings strictly inside the curve (circles: anywhere).
    std::vector<Crossing> cuts;
    for (const Crossing& x : crossingsOn(s, c, tol)) {
        const bool inside = !hasEnds(c) ||
                            (length(x.at - pointAt(s, c, 0.0)) > tol && length(x.at - pointAt(s, c, end)) > tol);
        if (inside && std::none_of(cuts.begin(), cuts.end(), [&](const Crossing& y) { return length(y.at - x.at) < tol; })) {
            cuts.push_back(x);
        }
    }

    if (c.type == CurveType::Spline) {
        return trimSpline(s, c, cuts, tp, tol);
    }
    if (c.type == CurveType::Conic) {
        return trimConic(s, c, cuts, tp);
    }
    if (c.type == CurveType::Circle || (c.type == CurveType::Ellipse && !hasEnds(c))) {
        if (cuts.size() < 2) {
            return s.remove(id);
        }
        // Keep the arc from the first cut after the pick round to the last cut before it.
        const auto after = std::find_if(cuts.begin(), cuts.end(), [tp](const Crossing& x) { return x.t > tp; });
        const Crossing hi = after == cuts.end() ? cuts.front() : *after;
        const Crossing lo = after == cuts.begin() ? cuts.back() : *(after == cuts.end() ? cuts.end() - 1 : after - 1);
        const Id p1 = s.addPoint(hi.at.x, hi.at.y);
        const Id p2 = s.addPoint(lo.at.x, lo.at.y);
        dropConstraints(s, [id](const Constraint& k) { return k.type == ConstraintType::Fix && refersTo(k, id); });
        Curve* k = s.curve(id);
        const bool circle = k->type == CurveType::Circle;
        if (circle) {
            k->type = CurveType::Arc;
            k->radius = 0.0;
        }
        k->p1 = p1; // an ellipse becomes a partial one, counter-clockwise like the arc
        k->p2 = p2;
        s.point(p1)->owner = id;
        s.point(p2)->owner = id;
        if (circle) {
            s.renumber(id);
        }
        s.addRelation(ConstraintType::PointOnCurve, {p1, hi.other});
        s.addRelation(ConstraintType::PointOnCurve, {p2, lo.other});
        return true;
    }

    const Crossing* lo = nullptr;
    const Crossing* hi = nullptr;
    for (const Crossing& x : cuts) {
        if (x.t < tp) {
            lo = &x;
        } else if (!hi) {
            hi = &x;
        }
    }
    if (!lo && !hi) {
        return s.remove(id);
    }
    if (!lo || !hi) {
        // Cut off the start (up to hi) or the end (from lo).
        const Crossing x = lo ? *lo : *hi;
        const Id moving = lo ? c.p2 : c.p1;
        detachPoint(s, moving);
        dropExtentConstraints(s, id);
        movePoint(s, moving, x.at);
        s.addRelation(ConstraintType::PointOnCurve, {moving, x.other});
        return true;
    }
    // Cut out the middle: the curve keeps [0, lo], a new one takes [hi, end].
    const Crossing a = *lo, b = *hi;
    dropExtentConstraints(s, id);
    const P2 tail = pointOf(s, c.p2);
    Id piece = 0;
    if (c.type == CurveType::Line) {
        piece = s.addLine(b.at.x, b.at.y, tail.x, tail.y);
    } else if (c.type == CurveType::Ellipse) {
        const P2 ce = centerOf(s, c);
        piece = s.addEllipse(ce, pointOf(s, c.points[0]), length(pointOf(s, c.points[1]) - ce), &b.at, &tail);
        if (!piece) {
            return false;
        }
    } else {
        const P2 ce = centerOf(s, c);
        piece = s.addArc(ce.x, ce.y, b.at.x, b.at.y, tail.x, tail.y);
    }
    const Curve n = *s.curve(piece);
    s.curve(piece)->construction = c.construction;
    retarget(s, c.p2, n.p2);
    movePoint(s, c.p2, a.at);
    s.addRelation(ConstraintType::PointOnCurve, {c.p2, a.other});
    s.addRelation(ConstraintType::PointOnCurve, {n.p1, b.other});
    if (c.type == CurveType::Line) {
        s.addRelation(ConstraintType::Collinear, {id, piece});
    } else if (c.type == CurveType::Ellipse) {
        // The same ellipse: its centre and both half axes held together.
        for (const auto& [from, to] : {std::pair{c.center, n.center}, std::pair{c.points[0], n.points[0]}, std::pair{c.points[1], n.points[1]}}) {
            s.addRelation(ConstraintType::Coincident, {from, to});
        }
    } else {
        s.addRelation(ConstraintType::Coincident, {c.center, n.center});
        s.addRelation(ConstraintType::Equal, {id, piece});
    }
    return true;
}

bool extend(Sketch& s, Id id, P2 pick) {
    const Curve* found = s.curve(id);
    if (!found || (found->type != CurveType::Line && found->type != CurveType::Arc) || s.copyOf(id)) {
        return false;
    }
    const Curve c = *found;
    const double tol = tolerance(s);
    const bool atEnd = length(pick - pointOf(s, c.p2)) <= length(pick - pointOf(s, c.p1));
    const Id moving = atEnd ? c.p2 : c.p1;
    const P2 from = pointOf(s, moving);

    double best = 1e300;
    P2 target;
    Id hit = 0;
    for (const Curve& o : s.curves()) {
        if (o.id == id) {
            continue;
        }
        for (const P2& p : meetingPoints(s, c, o, true, tol)) {
            if (length(p - from) < tol) {
                continue;
            }
            double how = -1.0; // how far beyond the end, in the curve's own parameter
            if (c.type == CurveType::Line) {
                const double t = parameterOf(s, c, p);
                how = atEnd ? t - 1.0 : -t;
            } else {
                const P2 ce = centerOf(s, c);
                const double delta = atEnd ? wrap(angleOf(p - ce) - angleOf(from - ce)) : wrap(angleOf(from - ce) - angleOf(p - ce));
                how = arcSweep(s, c) + delta < kTwoPi - 1e-6 ? delta : -1.0;
            }
            if (how > 1e-12 && how < best) {
                best = how;
                target = p;
                hit = o.id;
            }
        }
    }
    if (!hit) {
        return false;
    }
    detachPoint(s, moving);
    dropExtentConstraints(s, id);
    movePoint(s, moving, target);
    s.addRelation(ConstraintType::PointOnCurve, {moving, hit});
    return true;
}

// --- Fillet, slot, polygon -----------------------------------------------------------------------

std::optional<Id> filletCorner(Sketch& s, Id corner, double radius, bool addDimension) {
    const Point* cp = s.point(corner);
    if (!cp || radius <= 0.0) {
        return std::nullopt;
    }
    const double tol = tolerance(s);
    const P2 v{cp->x, cp->y};
    // (line or arc, its end at the corner). Construction lines meeting there (a centre rectangle's
    // diagonals) stay at the sharp corner; they are rounded only where nothing else meets.
    std::vector<std::pair<Id, Id>> ends, construction;
    for (const Curve& k : s.curves()) {
        if (k.type != CurveType::Line && k.type != CurveType::Arc) {
            continue;
        }
        for (Id e : {k.p1, k.p2}) {
            if (length(pointOf(s, e) - v) < tol) {
                if (s.copyOf(k.id)) {
                    return std::nullopt; // a pattern's copy takes its corners from its seed
                }
                (k.construction ? construction : ends).emplace_back(k.id, e);
            }
        }
    }
    if (ends.empty()) {
        ends = construction;
    }
    if (ends.size() != 2 || ends[0].first == ends[1].first) {
        return std::nullopt;
    }
    const Id l1 = ends[0].first, e1 = ends[0].second;
    const Id l2 = ends[1].first, e2 = ends[1].second;
    // Lines that are patterned are rounded in every copy: the arc becomes a seed beside them. With only
    // one of the two patterned the copies could not follow.
    std::vector<Id> patterns;
    for (const Pattern& p : s.patterns()) {
        const auto seeds = [&p](Id id) { return std::find(p.seeds.begin(), p.seeds.end(), id) != p.seeds.end(); };
        if (seeds(l1) != seeds(l2)) {
            return std::nullopt;
        }
        if (seeds(l1)) {
            patterns.push_back(p.id);
        }
    }
    const Id o1 = otherEnd(*s.curve(l1), e1), o2 = otherEnd(*s.curve(l2), e2);
    // How each leaves the corner, and where the middle of a round of this radius can be: beside a line or
    // round the arc's centre, on the side the other one goes.
    const auto leaves = [&](Id curve, Id end, Id other) {
        const Curve& k = *s.curve(curve);
        if (k.type == CurveType::Line) {
            return normalized(pointOf(s, other) - v);
        }
        const P2 out = perpendicular(normalized(v - centerOf(s, k))); // counter-clockwise, as arcs run
        return end == k.p1 ? out : out * -1.0;
    };
    const P2 u1 = leaves(l1, e1, o1), u2 = leaves(l2, e2, o2);
    if (std::abs(cross(u1, u2)) < 1e-6) {
        return std::nullopt; // one runs on from the other: nothing to round
    }
    const auto middles = [&](Id curve, P2 way, P2 towards) {
        const Curve& k = *s.curve(curve);
        P2 side = perpendicular(way);
        if (dot(side, towards) < 0.0) {
            side = side * -1.0;
        }
        Carrier c;
        if (k.type == CurveType::Line) {
            c.a = v + side * radius;
            c.b = c.a + way;
        } else {
            c.line = false;
            c.c = centerOf(s, k);
            c.r = radiusOf(s, k) + (dot(side, c.c - v) > 0.0 ? -radius : radius);
        }
        return c;
    };
    const Carrier m1 = middles(l1, u1, u2), m2 = middles(l2, u2, u1);
    if ((!m1.line && m1.r <= tol) || (!m2.line && m2.r <= tol)) {
        return std::nullopt; // larger than the arc it would lie in
    }
    // Where the round meets each, when that is on the curve between the corner and its other end.
    const auto touches = [&](Id curve, Id end, Id other, P2 center) -> std::optional<P2> {
        const Curve& k = *s.curve(curve);
        if (k.type == CurveType::Line) {
            const P2 way = normalized(pointOf(s, other) - v);
            const double along = dot(center - v, way);
            return along > tol && along < length(pointOf(s, other) - v) - tol ? std::optional(v + way * along) : std::nullopt;
        }
        const P2 c = centerOf(s, k);
        const double r = radiusOf(s, k), sweep = arcSweep(s, k);
        const P2 at = c + normalized(center - c) * r;
        const double turned = end == k.p1 ? wrap(angleOf(at - c) - angleOf(v - c)) : wrap(angleOf(v - c) - angleOf(at - c));
        return turned * r > tol && turned * r < sweep * r - tol ? std::optional(at) : std::nullopt;
    };
    std::optional<P2> best, on1, on2;
    for (const P2& p : meet(m1, m2, tol)) {
        const std::optional<P2> a = touches(l1, e1, o1, p), b = touches(l2, e2, o2, p);
        if (a && b && (!best || length(p - v) < length(*best - v))) {
            best = p, on1 = a, on2 = b;
        }
    }
    if (!best) {
        return std::nullopt; // the radius does not fit between them
    }
    const P2 center = *best, t1 = *on1, t2 = *on2;
    const bool ccw = cross(t1 - center, t2 - center) > 0.0;
    const Id arc = ccw ? s.addArc(center.x, center.y, t1.x, t1.y, t2.x, t2.y) : s.addArc(center.x, center.y, t2.x, t2.y, t1.x, t1.y);
    const Curve a = *s.curve(arc);
    s.curve(arc)->construction = s.curve(l1)->construction && s.curve(l2)->construction;
    const Id at1 = ccw ? a.p1 : a.p2, at2 = ccw ? a.p2 : a.p1;

    // The virtual sharp takes over what held the corner; line lengths become sharp-to-end distances.
    const Id sharp = s.addPoint(v.x, v.y);
    s.point(sharp)->construction = true;
    for (Constraint& k : s.constraints()) {
        if (k.type == ConstraintType::Distance && k.refs.size() == 1 && (k.refs[0] == l1 || k.refs[0] == l2) &&
            s.curve(k.refs[0])->type == CurveType::Line) {
            k.refs = {sharp, k.refs[0] == l1 ? o1 : o2};
        }
    }
    dropConstraints(s, [&](const Constraint& k) {
        const auto shorter = [&](Id l) { // arcs stay as large as they were
            return refersTo(k, l) && (k.type == ConstraintType::Midpoint || k.type == ConstraintType::Fix ||
                                      (k.type == ConstraintType::Equal && s.curve(l)->type == CurveType::Line));
        };
        return shorter(l1) || shorter(l2);
    });
    retarget(s, e1, sharp);
    retarget(s, e2, sharp);
    dropConstraints(s, [](const Constraint& k) { // the corner's own coincidence, now sharp-to-sharp
        std::vector<Id> r = k.refs;
        std::sort(r.begin(), r.end());
        return std::adjacent_find(r.begin(), r.end()) != r.end();
    });
    movePoint(s, e1, t1);
    movePoint(s, e2, t2);
    s.addRelation(ConstraintType::PointOnCurve, {sharp, l1});
    s.addRelation(ConstraintType::PointOnCurve, {sharp, l2});
    s.addRelation(ConstraintType::Coincident, {e1, at1});
    s.addRelation(ConstraintType::Coincident, {e2, at2});
    s.addRelation(ConstraintType::Tangent, {l1, arc});
    s.addRelation(ConstraintType::Tangent, {l2, arc});
    if (addDimension) {
        if (Constraint* dim = s.constraint(s.addDimension(ConstraintType::Radius, {arc}, radius))) {
            const P2 label = v + normalized(v - center) * (0.8 * radius + 2.0);
            dim->labelX = label.x;
            dim->labelY = label.y;
        }
    }
    for (const Id p : patterns) {
        s.pattern(p)->seeds.push_back(arc);
        s.updatePattern(p);
    }
    return arc;
}

std::array<Id, 5> addSlot(Sketch& s, P2 c1, P2 c2, double halfWidth) {
    const P2 u = normalized(c2 - c1);
    const P2 n = perpendicular(u) * halfWidth;
    const P2 a1 = c1 + n, b1 = c1 - n, a2 = c2 + n, b2 = c2 - n;
    const Id arc1 = s.addArc(c1.x, c1.y, a1.x, a1.y, b1.x, b1.y); // round the far side of c1
    const Id arc2 = s.addArc(c2.x, c2.y, b2.x, b2.y, a2.x, a2.y); // round the far side of c2
    const Id top = s.addLine(a2.x, a2.y, a1.x, a1.y);
    const Id bottom = s.addLine(b1.x, b1.y, b2.x, b2.y);
    const Id axis = s.addLine(c1.x, c1.y, c2.x, c2.y);
    s.curve(axis)->construction = true;
    const Curve k1 = *s.curve(arc1), k2 = *s.curve(arc2), t = *s.curve(top), b = *s.curve(bottom), x = *s.curve(axis);
    s.addRelation(ConstraintType::Coincident, {k2.p2, t.p1});
    s.addRelation(ConstraintType::Coincident, {t.p2, k1.p1});
    s.addRelation(ConstraintType::Coincident, {k1.p2, b.p1});
    s.addRelation(ConstraintType::Coincident, {b.p2, k2.p1});
    s.addRelation(ConstraintType::Coincident, {x.p1, k1.center});
    s.addRelation(ConstraintType::Coincident, {x.p2, k2.center});
    s.addRelation(ConstraintType::Tangent, {top, arc1});
    s.addRelation(ConstraintType::Tangent, {top, arc2});
    s.addRelation(ConstraintType::Tangent, {bottom, arc1});
    s.addRelation(ConstraintType::Tangent, {bottom, arc2});
    s.addRelation(ConstraintType::Equal, {arc1, arc2});
    return {arc1, arc2, top, bottom, axis};
}

std::vector<Id> addPolygon(Sketch& s, P2 center, P2 vertex, int sides) {
    if (sides < 3) {
        return {};
    }
    const double r = length(vertex - center);
    const double a0 = angleOf(vertex - center);
    std::vector<P2> corners;
    for (int i = 0; i < sides; ++i) {
        const double a = a0 + kTwoPi * i / sides;
        corners.push_back(center + P2{std::cos(a), std::sin(a)} * r);
    }
    std::vector<Id> out;
    for (int i = 0; i < sides; ++i) {
        const P2 p = corners[static_cast<size_t>(i)], q = corners[static_cast<size_t>((i + 1) % sides)];
        out.push_back(s.addLine(p.x, p.y, q.x, q.y));
    }
    const Id circle = s.addCircle(center.x, center.y, r);
    s.curve(circle)->construction = true;
    for (int i = 0; i < sides; ++i) {
        const Curve a = *s.curve(out[static_cast<size_t>(i)]);
        const Curve b = *s.curve(out[static_cast<size_t>((i + 1) % sides)]);
        s.addRelation(ConstraintType::Coincident, {a.p2, b.p1});
        s.addRelation(ConstraintType::PointOnCurve, {a.p1, circle});
        if (i > 0) {
            s.addRelation(ConstraintType::Equal, {out[0], out[static_cast<size_t>(i)]});
        }
    }
    out.push_back(circle);
    return out;
}

// --- Offset -------------------------------------------------------------------------------------

namespace {

struct Step { // one curve walked along a chain
    Id curve = 0;
    bool reversed = false; // walked from p2 to p1
};

Id walkStart(const Curve& k, bool reversed) { return reversed ? k.p2 : k.p1; }
Id walkEnd(const Curve& k, bool reversed) { return reversed ? k.p1 : k.p2; }

// Groups lines and arcs into chains joined end to end (by position).
std::vector<std::pair<std::vector<Step>, bool>> chainsOf(const Sketch& s, std::vector<Id> ids, double tol) {
    std::vector<std::pair<std::vector<Step>, bool>> out;
    auto ends = [&](Id id) {
        const Curve* k = s.curve(id);
        return std::pair<P2, P2>{pointOf(s, k->p1), pointOf(s, k->p2)};
    };
    auto degree = [&](P2 p) {
        int n = 0;
        for (Id id : ids) {
            const auto [a, b] = ends(id);
            n += (length(a - p) < tol) + (length(b - p) < tol);
        }
        return n;
    };
    while (!ids.empty()) {
        // Start an open chain at a free end if there is one.
        size_t seed = 0;
        bool reversed = false;
        bool open = false;
        for (size_t i = 0; i < ids.size() && !open; ++i) {
            const auto [a, b] = ends(ids[i]);
            if (degree(a) == 1) {
                seed = i, reversed = false, open = true;
            } else if (degree(b) == 1) {
                seed = i, reversed = true, open = true;
            }
        }
        std::vector<Step> chain{{ids[seed], reversed}};
        ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(seed));
        const P2 first = pointOf(s, walkStart(*s.curve(chain[0].curve), reversed));
        bool closed = false;
        while (true) {
            const P2 at = pointOf(s, walkEnd(*s.curve(chain.back().curve), chain.back().reversed));
            if (chain.size() > 1 && length(at - first) < tol) {
                closed = true;
                break;
            }
            auto next = std::find_if(ids.begin(), ids.end(), [&](Id id) {
                const auto [a, b] = ends(id);
                return length(a - at) < tol || length(b - at) < tol;
            });
            if (next == ids.end()) {
                if (chain.size() == 1 && length(at - first) < tol) {
                    closed = true; // a single closed curve
                }
                break;
            }
            chain.push_back({*next, length(ends(*next).first - at) >= tol});
            ids.erase(next);
        }
        out.emplace_back(std::move(chain), closed);
    }
    return out;
}

struct OffsetCurve {
    bool line = true;
    P2 a, b;       // walk start and end
    P2 c;          // arc centre
    double r = 0.0;
    bool ccw = true; // arcs: walked counter-clockwise
    bool spline = false;
    std::vector<P2> pts; // splines: the points the offset curve passes through, a first and b last
};

// Points `distance` to the right of a spline walked from start to end (or the other way), a few
// per knot span: the offset of a spline is not a spline, so a fit spline through these stands in
// for it. Nothing if the offset folds back on itself (the distance is beyond the curvature).
std::optional<std::vector<P2>> splineOffsetPoints(const BSpline& b, bool reversed, double distance) {
    // Samples spread evenly over the offset by a measure of both its length and how far it turns
    // (one for each 1/24 of its length, or four a span if more, and one for every 11 degrees):
    // the offset of a tight bend (an ellipse's ends) bends tighter still, and the spline through
    // the samples follows it best when their spacing changes gradually.
    std::vector<P2> fine;
    std::vector<double> ft;
    b.sample(32, fine, &ft, 512);
    std::vector<P2> heading, off;
    for (size_t i = 0; i < fine.size(); ++i) {
        heading.push_back(normalized(b.derivative(ft[i])));
        off.push_back(fine[i] + P2{heading[i].y, -heading[i].x} * (reversed ? -distance : distance));
    }
    double total = 0.0;
    for (size_t i = 1; i < off.size(); ++i) {
        total += length(off[i] - off[i - 1]);
    }
    const double step = total / std::max(24, 4 * std::max(1, b.spans()));
    std::vector<double> measure{0.0};
    for (size_t i = 1; i < off.size(); ++i) {
        const double turn = std::acos(std::clamp(dot(heading[i - 1], heading[i]), -1.0, 1.0));
        measure.push_back(measure.back() + length(off[i] - off[i - 1]) / std::max(step, 1e-300) + turn / (kPi / 16.0));
    }
    const int count = std::max(2, static_cast<int>(std::ceil(measure.back() - 1e-9)));
    std::vector<double> ts;
    size_t j = 0;
    for (int k = 0; k <= count; ++k) {
        const double target = measure.back() * k / count;
        while (j + 2 < measure.size() && measure[j + 1] < target) {
            ++j;
        }
        const double run = measure[j + 1] - measure[j];
        const double f = run > 0.0 ? std::clamp((target - measure[j]) / run, 0.0, 1.0) : 0.0;
        ts.push_back(ft[j] + (ft[j + 1] - ft[j]) * f);
    }
    std::vector<P2> pts;
    for (double t : ts) {
        pts.push_back(b.at(t));
    }
    if (b.closed) {
        pts.pop_back();
        ts.pop_back();
    }
    if (reversed) {
        std::reverse(pts.begin(), pts.end());
        std::reverse(ts.begin(), ts.end());
    }
    std::vector<P2> out;
    for (size_t i = 0; i < pts.size(); ++i) {
        P2 t = normalized(b.derivative(ts[i]));
        if (reversed) {
            t = t * -1.0;
        }
        out.push_back(pts[i] + P2{t.y, -t.x} * distance);
    }
    for (size_t i = 0; i + 1 < out.size(); ++i) {
        if (dot(out[i + 1] - out[i], pts[i + 1] - pts[i]) <= 0.0) {
            return std::nullopt;
        }
    }
    return out;
}

// The curve as a polyline for finding where neighbouring offsets meet: a spline's points with
// long straight runs beyond both ends along its end directions.
std::vector<P2> reachOf(const OffsetCurve& o, double reach) {
    std::vector<P2> p = o.pts;
    const P2 head = normalized(p[0] - p[1]), tail = normalized(p.back() - p[p.size() - 2]);
    p.insert(p.begin(), p.front() + head * reach);
    p.push_back(p.back() + tail * reach);
    return p;
}

// Where two neighbouring offset curves meet near `joint` when one of them is a spline, with the
// segment of each spline's reach polyline it lies on (for cutting the spline back or running it on).
struct Meeting {
    P2 at;
    size_t segE = 0, segF = 0;
};

std::optional<Meeting> meetOffsets(const OffsetCurve& e, const OffsetCurve& f, P2 joint, double reach, double tol) {
    auto carrier = [](const OffsetCurve& o) {
        Carrier g;
        g.line = o.line, g.a = o.a, g.b = o.b, g.c = o.c, g.r = o.r;
        return g;
    };
    const std::vector<P2> pe = e.spline ? reachOf(e, reach) : std::vector<P2>{};
    const std::vector<P2> pf = f.spline ? reachOf(f, reach) : std::vector<P2>{};
    std::optional<Meeting> best;
    auto consider = [&](P2 x, size_t i, size_t j) {
        if (!best || length(x - joint) < length(best->at - joint)) {
            best = Meeting{x, i, j};
        }
    };
    auto onSegment = [tol](P2 x, P2 a, P2 b) {
        const P2 d = b - a;
        const double t = dot(x - a, d) / std::max(1e-300, dot(d, d));
        return t >= -tol && t <= 1.0 + tol;
    };
    if (e.spline && f.spline) {
        for (size_t i = 0; i + 1 < pe.size(); ++i) {
            for (size_t j = 0; j + 1 < pf.size(); ++j) {
                Carrier g, h;
                g.a = pe[i], g.b = pe[i + 1], h.a = pf[j], h.b = pf[j + 1];
                for (const P2& x : meet(g, h, tol)) {
                    if (onSegment(x, pe[i], pe[i + 1]) && onSegment(x, pf[j], pf[j + 1])) {
                        consider(x, i, j);
                    }
                }
            }
        }
        return best;
    }
    const std::vector<P2>& poly = e.spline ? pe : pf;
    const Carrier other = carrier(e.spline ? f : e);
    for (size_t i = 0; i + 1 < poly.size(); ++i) {
        Carrier g;
        g.a = poly[i], g.b = poly[i + 1];
        for (const P2& x : meet(g, other, tol)) {
            if (onSegment(x, poly[i], poly[i + 1])) {
                consider(x, i, i);
            }
        }
    }
    return best;
}

// Ends a spline offset at x, found on segment `seg` of its reach polyline: the points past it go,
// and x becomes the last (or, at its start, the first) point.
void endSplineAt(OffsetCurve& o, P2 x, size_t seg, bool atEnd, double tol) {
    std::vector<P2>& p = o.pts;
    if (atEnd) {
        // Reach segment seg runs between reach points seg and seg + 1, i.e. points seg - 1 and seg.
        p.resize(std::min(p.size(), seg));
        if (!p.empty() && length(p.back() - x) < 100.0 * tol) {
            p.pop_back();
        }
        p.push_back(x);
    } else {
        p.erase(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(std::min(p.size(), seg)));
        if (!p.empty() && length(p.front() - x) < 100.0 * tol) {
            p.erase(p.begin());
        }
        p.insert(p.begin(), x);
    }
    if (p.size() < 2) {
        p = {o.a, o.b};
    }
    o.a = p.front();
    o.b = p.back();
}

// A curve of a chain as it is, walked the chain's way.
OffsetCurve asItIs(const Sketch& s, const Step& step) {
    const Curve& k = *s.curve(step.curve);
    OffsetCurve o;
    o.a = pointOf(s, walkStart(k, step.reversed));
    o.b = pointOf(s, walkEnd(k, step.reversed));
    o.line = k.type == CurveType::Line;
    if (isFreeform(k)) {
        o.spline = true;
        splineOf(s, k)->sample(8, o.pts);
        if (step.reversed) {
            std::reverse(o.pts.begin(), o.pts.end());
        }
    } else if (!o.line) {
        o.c = centerOf(s, k);
        o.r = radiusOf(s, k);
        o.ccw = !step.reversed;
    }
    return o;
}

// How far an arc runs from its start: positive counter-clockwise.
double sweepOf(const OffsetCurve& o) {
    double sweep = angleOf(o.b - o.c) - angleOf(o.a - o.c);
    while (o.ccw && sweep <= 1e-12) {
        sweep += kTwoPi;
    }
    while (!o.ccw && sweep >= -1e-12) {
        sweep -= kTwoPi;
    }
    return sweep;
}

// Points along a curve, both ends among them.
std::vector<P2> along(const OffsetCurve& o) {
    std::vector<P2> pts;
    if (o.spline) {
        pts = o.pts;
        pts.front() = o.a;
        pts.back() = o.b;
    } else if (o.line) {
        constexpr int n = 16;
        for (int i = 0; i <= n; ++i) {
            pts.push_back(i == n ? o.b : o.a + (o.b - o.a) * (static_cast<double>(i) / n));
        }
    } else {
        const double from = angleOf(o.a - o.c), sweep = sweepOf(o);
        const int n = std::max(2, static_cast<int>(std::ceil(std::abs(sweep) / (kPi / 90.0))));
        for (int i = 0; i <= n; ++i) {
            const double a = from + sweep * i / n;
            pts.push_back(i == 0 ? o.a : i == n ? o.b : o.c + P2{std::cos(a), std::sin(a)} * o.r);
        }
    }
    return pts;
}

double distanceTo(const OffsetCurve& o, P2 p) {
    const auto toLine = [p](P2 a, P2 b) {
        const P2 d = b - a;
        const double t = std::clamp(dot(p - a, d) / std::max(1e-300, dot(d, d)), 0.0, 1.0);
        return length(p - (a + d * t));
    };
    if (o.spline) {
        double least = length(p - o.pts.front());
        for (size_t i = 0; i + 1 < o.pts.size(); ++i) {
            least = std::min(least, toLine(o.pts[i], o.pts[i + 1]));
        }
        return least;
    }
    if (o.line) {
        return toLine(o.a, o.b);
    }
    double round = angleOf(p - o.c) - angleOf(o.a - o.c); // from the start, the way the arc runs
    round = std::fmod((o.ccw ? round : -round) + 2.0 * kTwoPi, kTwoPi);
    return round <= std::abs(sweepOf(o)) ? std::abs(length(p - o.c) - o.r) : std::min(length(p - o.a), length(p - o.b));
}

// Whether the offset of a closed outline (which runs counter-clockwise) is one: everywhere at least as far
// from the outline as it was moved, on its right side and running the same way round. Where a shape is
// narrower than the offset is wide, what the sides that are left enclose can lie anywhere.
bool isOffsetOf(const std::vector<OffsetCurve>& made, const std::vector<OffsetCurve>& source, double distance, double tol) {
    double slack = 100.0 * tol;
    const auto outline = [&](const std::vector<OffsetCurve>& curves) {
        std::vector<P2> all;
        for (const OffsetCurve& o : curves) {
            const std::vector<P2> pts = along(o);
            all.insert(all.end(), pts.begin(), pts.end() - 1);
            for (size_t i = 1; o.spline && i + 1 < pts.size(); ++i) { // how far a spline is from its points' line
                const P2 chord = pts[i + 1] - pts[i - 1];
                const double off = std::abs(cross(chord, pts[i] - pts[i - 1])) / std::max(length(chord), 1e-300);
                slack = std::max(slack, 0.05 * std::abs(distance) + off);
            }
        }
        return all;
    };
    const std::vector<P2> before = outline(source), after = outline(made);
    if (polygonArea(after) <= 0.0) {
        return false;
    }
    const double least = std::abs(distance) - slack;
    const auto clear = [least](const std::vector<P2>& pts, const std::vector<OffsetCurve>& of) {
        return std::all_of(pts.begin(), pts.end(), [&](P2 p) {
            return std::all_of(of.begin(), of.end(), [&](const OffsetCurve& o) { return distanceTo(o, p) >= least; });
        });
    };
    if (!clear(after, source) || !clear(before, made)) {
        return false;
    }
    const std::vector<P2>&inner = distance > 0.0 ? before : after, &outer = distance > 0.0 ? after : before;
    return pointInPolygon(inner.front(), outer);
}

// Whether curves joined one after another cross (or run back over) each other away from their joints.
bool crosses(const std::vector<OffsetCurve>& chain, bool closed, double tol) {
    struct Piece {
        std::vector<P2> pts;
        P2 low, high;
    };
    std::vector<Piece> pieces;
    for (const OffsetCurve& o : chain) {
        Piece p;
        if (o.spline) {
            p.pts = o.pts;
            p.pts.front() = o.a;
            p.pts.back() = o.b;
        } else if (o.line) {
            p.pts = {o.a, o.b};
        } else {
            p.pts = along(o);
        }
        p.low = p.high = p.pts.front();
        for (const P2& q : p.pts) {
            p.low = {std::min(p.low.x, q.x), std::min(p.low.y, q.y)};
            p.high = {std::max(p.high.x, q.x), std::max(p.high.y, q.y)};
        }
        pieces.push_back(std::move(p));
    }
    const auto meets = [tol](P2 a, P2 b, P2 c, P2 d) {
        const P2 u = b - a, v = d - c;
        const double lu = length(u), lv = length(v), turn = cross(u, v);
        if (lu < tol || lv < tol) {
            return false;
        }
        if (std::abs(turn) < 1e-9 * lu * lv) { // side by side: over each other?
            if (std::abs(cross(u, c - a)) / lu > tol) {
                return false;
            }
            const double p = dot(c - a, u) / lu, q = dot(d - a, u) / lu;
            return std::min(std::max(p, q), lu) - std::max(std::min(p, q), 0.0) > 10.0 * tol;
        }
        const double t = cross(c - a, v) / turn, w = cross(c - a, u) / turn;
        return t * lu > tol && (1.0 - t) * lu > tol && w * lv > tol && (1.0 - w) * lv > tol;
    };
    const size_t n = pieces.size();
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            const Piece& e = pieces[i];
            const Piece& f = pieces[j];
            if (e.low.x > f.high.x + tol || f.low.x > e.high.x + tol || e.low.y > f.high.y + tol || f.low.y > e.high.y + tol) {
                continue;
            }
            const bool follows = j == i + 1, wraps = closed && i == 0 && j + 1 == n;
            for (size_t p = 0; p + 1 < e.pts.size(); ++p) {
                for (size_t q = 0; q + 1 < f.pts.size(); ++q) {
                    if ((follows && p + 2 == e.pts.size() && q == 0) || (wraps && p == 0 && q + 2 == f.pts.size())) {
                        continue; // the two at the joint
                    }
                    if (meets(e.pts[p], e.pts[p + 1], f.pts[q], f.pts[q + 1])) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

// Whether a corner of a closed outline lies on a side that is not its own.
bool touchesItself(const std::vector<OffsetCurve>& outline, double tol) {
    const size_t n = outline.size();
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < n; ++j) {
            if (j != i && (j + 1) % n != i && !outline[j].spline && distanceTo(outline[j], outline[i].a) < 10.0 * tol) {
                return true;
            }
        }
    }
    return false;
}

// The offset of those curves of a chain (`keep`, in order) that are left of it.
struct ChainOffset {
    std::vector<OffsetCurve> curves;
    std::vector<bool> joined, smooth; // to the next one
    std::vector<P2> way;              // of lines: how the source runs
    bool possible = true;
};

// `ends`: where each of them meets the next, as far as that is known.
ChainOffset offsetOf(const Sketch& s, const std::vector<Step>& chain, const std::vector<size_t>& keep, bool closed, double distance,
                     double tol, const std::vector<P2>* ends = nullptr) {
    ChainOffset r;
    std::vector<P2> joints; // original joint positions, for picking among intersections
    // Each curve moved to its right (walking direction) by `distance`.
    for (const size_t i : keep) {
        const Step& st = chain[i];
        const Curve& k = *s.curve(st.curve);
        const P2 a = pointOf(s, walkStart(k, st.reversed)), b = pointOf(s, walkEnd(k, st.reversed));
        OffsetCurve o;
        if (isFreeform(k)) {
            auto made = splineOffsetPoints(*splineOf(s, k), st.reversed, distance);
            if (!made) {
                r.possible = false;
                return r;
            }
            o.line = false;
            o.spline = true;
            o.pts = std::move(*made);
            o.a = o.pts.front();
            o.b = o.pts.back();
        } else if (k.type == CurveType::Line) {
            const P2 t = normalized(b - a);
            const P2 right{t.y, -t.x};
            o.a = a + right * distance;
            o.b = b + right * distance;
        } else {
            o.line = false;
            o.c = centerOf(s, k);
            o.ccw = !st.reversed;
            o.r = radiusOf(s, k) + (o.ccw ? distance : -distance);
            o.a = o.c + normalized(a - o.c) * std::max(o.r, 0.0);
            o.b = o.c + normalized(b - o.c) * std::max(o.r, 0.0);
        }
        r.curves.push_back(o);
        r.way.push_back(b - a);
        joints.push_back(b);
    }
    if (ends) {
        joints = *ends;
    }
    // Join neighbours where their offsets meet: the whole lines and circles they are on, as one that was cut to
    // its first joint may have no length left.
    std::vector<OffsetCurve>& out = r.curves;
    const std::vector<OffsetCurve> uncut = out;
    const size_t n = out.size();
    r.joined.assign(n, false);
    r.smooth.assign(n, false);
    for (size_t i = 0; i < n; ++i) {
        if (i + 1 == n && !closed) {
            break;
        }
        OffsetCurve& e = out[i];
        OffsetCurve& f = out[(i + 1) % n];
        if (length(e.b - f.a) < tol * 100.0) {
            f.a = e.b;
            if (f.spline) {
                f.pts.front() = f.a;
            }
            r.joined[i] = r.smooth[i] = true;
            continue;
        }
        if (e.spline || f.spline) {
            const auto x = meetOffsets(e.spline ? e : uncut[i], f.spline ? f : uncut[(i + 1) % n], joints[i], 1e3 * scaleOf(s), tol);
            if (!x) {
                continue;
            }
            if (e.spline) {
                endSplineAt(e, x->at, x->segE, true, tol);
            }
            if (f.spline) {
                endSplineAt(f, x->at, e.spline ? x->segF : x->segE, false, tol);
            }
            e.b = f.a = x->at;
            r.joined[i] = true;
            continue;
        }
        const OffsetCurve &e0 = uncut[i], &f0 = uncut[(i + 1) % n];
        Carrier g, h;
        g.line = e0.line, g.a = e0.a, g.b = e0.b, g.c = e0.c, g.r = e0.r;
        h.line = f0.line, h.a = f0.a, h.b = f0.b, h.c = f0.c, h.r = f0.r;
        const std::vector<P2> xs = meet(g, h, tol);
        if (xs.empty()) {
            continue;
        }
        const P2 x = *std::min_element(xs.begin(), xs.end(), [&](const P2& p, const P2& q) {
            return length(p - joints[i]) < length(q - joints[i]);
        });
        e.b = f.a = x;
        r.joined[i] = true;
    }
    return r;
}

// The offset of a chain. Curves that shrink to nothing on the way (the rounds of a corner, a short chamfer, the
// floor of a slot that closes) are left out, `keep` says which are in it. Nothing possible: none is left.
ChainOffset offsetWithoutVanished(const Sketch& s, const std::vector<Step>& chain, std::vector<size_t>& keep, bool closed,
                                  double distance, double tol) {
    const auto measureOf = [&](const ChainOffset& o, size_t i) { // what gets to 0 when a curve vanishes
        const OffsetCurve& c = o.curves[i];
        return c.spline ? 1.0 : c.line ? dot(c.b - c.a, o.way[i]) / std::max(length(o.way[i]), tol) : c.r;
    };
    const std::vector<size_t> all = keep;
    while (true) {
        ChainOffset now = offsetOf(s, chain, keep, closed, distance, tol);
        if (!now.possible) {
            return now;
        }
        // Of those gone at this distance, the one that went first; the others may be there without it.
        const ChainOffset start = offsetOf(s, chain, keep, closed, 0.0, tol);
        size_t first = keep.size();
        double soonest = 2.0;
        for (size_t i = 0; i < keep.size(); ++i) {
            const double left = measureOf(now, i);
            if (left > tol) {
                continue;
            }
            const double was = std::max(measureOf(start, i), 0.0);
            const double when = was / std::max(was - left, 1e-300); // of the whole distance
            if (when < soonest) {
                soonest = when;
                first = i;
            }
        }
        const size_t least = closed ? 3 : 1;
        if (first < keep.size()) {
            keep.erase(keep.begin() + static_cast<std::ptrdiff_t>(first));
        } else if (keep.size() == all.size()) {
            return now;
        } else {
            // Sides that came to face each other: a slot that closed goes, and two pieces of one line become one.
            bool changed = false;
            for (size_t i = 0; i < keep.size() && !changed; ++i) {
                const size_t next = (i + 1) % keep.size();
                if (now.joined[i] && !now.smooth[i]) {
                    continue;
                }
                if ((i + 1 == keep.size() && !closed) || next == i || (keep[i] + 1) % chain.size() == keep[next]) {
                    continue; // they were neighbours from the start
                }
                const OffsetCurve &e = now.curves[i], &f = now.curves[next];
                if (!e.line || !f.line || e.spline || f.spline) {
                    if (!now.joined[i]) {
                        now.possible = false;
                        return now;
                    }
                    continue;
                }
                const double turn = cross(normalized(now.way[i]), normalized(now.way[next]));
                if (std::abs(turn) > 1e-9) {
                    continue;
                }
                const bool sameWay = dot(now.way[i], now.way[next]) > 0.0;
                if (!sameWay) {
                    keep.erase(keep.begin() + static_cast<std::ptrdiff_t>(std::max(i, next)));
                    keep.erase(keep.begin() + static_cast<std::ptrdiff_t>(std::min(i, next)));
                } else if (std::abs(cross(normalized(now.way[i]), f.a - e.a)) < 100.0 * tol) {
                    keep.erase(keep.begin() + static_cast<std::ptrdiff_t>(next));
                } else {
                    now.possible = false; // side by side: there is a step between them
                    return now;
                }
                changed = true;
            }
            if (!changed) {
                return now;
            }
        }
        if (keep.size() < least && !(closed && keep.size() == 2)) {
            now.possible = false;
            return now;
        }
    }
}

enum class Offsets { Found, None, Unknown };

// Which curves of a closed chain of lines and arcs (run counter-clockwise) its offset has, in order, and where each
// ends. Each is moved, the corners that open are drawn on to a point, and all are cut where they cross. What is
// left is the pieces that no other part of the outline is nearer to. None: nothing, or more than one outline.
Offsets offsetOutline(const Sketch& s, const std::vector<Step>& chain, double distance, double tol, std::vector<size_t>& keep,
                      std::vector<P2>& ends) {
    const double slack = 100.0 * tol, nudge = 3.0 * slack, wide = std::abs(distance);
    const size_t n = chain.size();
    std::vector<OffsetCurve> source, moved;
    std::vector<bool> gone(n, false); // arcs that shrink to nothing
    std::vector<P2> polygon;
    for (size_t i = 0; i < n; ++i) {
        source.push_back(asItIs(s, chain[i]));
        OffsetCurve o = source.back();
        if (o.spline || length(o.b - o.a) < tol) {
            return Offsets::Unknown;
        }
        const std::vector<P2> pts = along(o);
        polygon.insert(polygon.end(), pts.begin(), pts.end() - 1);
        if (o.line) {
            const P2 right = perpendicular(normalized(o.b - o.a)) * -1.0;
            o.a = o.a + right * distance;
            o.b = o.b + right * distance;
        } else {
            const double r = o.r + (o.ccw ? distance : -distance);
            gone[i] = r <= slack;
            o.a = o.c + (o.a - o.c) * (r / o.r);
            o.b = o.c + (o.b - o.c) * (r / o.r);
            o.r = r;
        }
        moved.push_back(o);
    }
    const auto carrier = [](const OffsetCurve& o) {
        Carrier g;
        g.line = o.line, g.a = o.a, g.b = o.b, g.c = o.c, g.r = o.r;
        return g;
    };
    const auto heading = [](const OffsetCurve& o, P2 at) {
        return o.line ? normalized(o.b - o.a) : perpendicular(normalized(at - o.c)) * (o.ccw ? 1.0 : -1.0);
    };
    const auto placeOn = [](const OffsetCurve& o, P2 p) { // how far along it, by length; not on it: beyond its ends
        if (o.line) {
            return dot(p - o.a, normalized(o.b - o.a));
        }
        const double whole = std::abs(sweepOf(o));
        double round = angleOf(p - o.c) - angleOf(o.a - o.c);
        round = std::fmod((o.ccw ? round : -round) + 2.0 * kTwoPi, kTwoPi);
        if (round > 0.5 * (whole + kTwoPi)) {
            round -= kTwoPi; // just before its start
        }
        return round * o.r;
    };
    const auto lengthOf = [](const OffsetCurve& o) { return o.line ? length(o.b - o.a) : std::abs(sweepOf(o)) * o.r; };
    std::vector<std::optional<double>> starts(n), stops(n); // where a side is cut by the ones before and after it
    // The corners that open: drawn on until they meet. The point of each, with the corner it is of.
    std::vector<std::vector<P2>> points(n);
    std::vector<OffsetCurve> drawn = moved;
    for (size_t i = 0; i < n; ++i) {
        const size_t next = (i + 1) % n;
        const P2 corner = source[i].b;
        if (!gone[i] && !gone[next] && length(moved[i].b - moved[next].a) < slack) {
            continue; // smooth
        }
        const P2 u = heading(source[i], corner), v = heading(source[next], corner);
        const double turn = cross(u, v);
        if (std::abs(turn) < 1e-6 && dot(u, v) < 0.0) {
            return Offsets::Unknown; // back along itself
        }
        const bool opens = std::abs(turn) >= 1e-6 && turn * distance > 0.0; // a round that is gone ends smoothly
        if (gone[i] || gone[next]) {
            if (opens) {
                return Offsets::Unknown;
            }
            continue;
        }
        const std::vector<P2> xs = meet(carrier(moved[i]), carrier(moved[next]), tol);
        if (xs.empty()) {
            if (opens) {
                return Offsets::Unknown;
            }
            continue;
        }
        const P2 x = *std::min_element(xs.begin(), xs.end(), [&](P2 p, P2 q) { return length(p - corner) < length(q - corner); });
        if (!opens) { // they cross: neither goes on past that
            const double t = placeOn(moved[i], x), u0 = placeOn(moved[next], x);
            if (t > slack && t < lengthOf(moved[i]) && u0 > 0.0 && u0 < lengthOf(moved[next]) - slack) {
                stops[i] = t;
                starts[next] = u0;
            }
            continue;
        }
        OffsetCurve on = moved[i], back = moved[next];
        on.a = moved[i].b, on.b = x, back.b = moved[next].a, back.a = x;
        if ((!on.line && std::abs(sweepOf(on)) > kPi) || (!back.line && std::abs(sweepOf(back)) > kPi)) {
            return Offsets::Unknown;
        }
        points[i].push_back(corner);
        for (const OffsetCurve& o : {on, back}) {
            const std::vector<P2> pts = along(o);
            points[i].insert(points[i].end(), pts.begin(), pts.end());
        }
        drawn[i].b = x;
        drawn[next].a = x;
    }
    // Rounds that are gone leave a sharp corner: the sides before and after them end where they cross.
    for (size_t i = 0; i < n; ++i) {
        size_t next = (i + 1) % n;
        if (gone[i] || !gone[next]) {
            continue;
        }
        while (gone[next]) {
            next = (next + 1) % n;
        }
        const std::vector<P2> xs = next == i ? std::vector<P2>{} : meet(carrier(moved[i]), carrier(moved[next]), tol);
        if (xs.empty()) {
            continue;
        }
        const P2 x = *std::min_element(xs.begin(), xs.end(), [&](P2 p, P2 q) { return length(p - moved[i].b) < length(q - moved[i].b); });
        const double t = placeOn(moved[i], x), u = placeOn(moved[next], x);
        if (t > slack && t < lengthOf(moved[i]) && u > 0.0 && u < lengthOf(moved[next]) - slack) {
            stops[i] = t;
            starts[next] = u;
        }
    }
    // Cut where they cross, in the order along each.
    struct Piece {
        size_t curve;
        P2 from, to;
    };
    std::vector<Piece> pieces;
    for (size_t i = 0; i < n; ++i) {
        if (gone[i]) {
            continue;
        }
        const OffsetCurve& o = drawn[i];
        const double whole = lengthOf(o);
        const double before = length(o.a - moved[i].a) < slack ? 0.0 : std::abs(placeOn(o, moved[i].a)); // drawn on by
        // From where the side before cuts it to where the next does; what a side is without them is no part of it.
        const double least = starts[i] ? before + *starts[i] : 0.0, most = stops[i] ? before + *stops[i] : whole;
        std::vector<std::pair<double, P2>> cuts{{0.0, o.a}, {whole, o.b}};
        const auto cutAt = [&](P2 p) {
            const double t = placeOn(o, p);
            if (t > slack && t < whole - slack) {
                cuts.emplace_back(t, p);
            }
        };
        for (size_t j = 0; j < n; ++j) {
            if (j == i || gone[j]) {
                continue;
            }
            const OffsetCurve& other = drawn[j];
            const double itsWhole = lengthOf(other);
            for (const P2 x : meet(carrier(o), carrier(other), tol)) {
                // Also just past its end: a strip this narrow is closed, and what it led to ends there.
                if (const double t = placeOn(other, x); t > -2.0 * nudge && t < itsWhole + 2.0 * nudge) {
                    cutAt(x);
                }
            }
            const bool same = o.line && other.line
                                  ? std::abs(cross(normalized(o.b - o.a), other.a - o.a)) < slack && std::abs(cross(normalized(o.b - o.a), other.b - o.a)) < slack
                                  : !o.line && !other.line && length(o.c - other.c) < slack && std::abs(o.r - other.r) < slack;
            if (same) { // on one line: cut where the other one ends
                cutAt(other.a);
                cutAt(other.b);
            }
        }
        std::sort(cuts.begin(), cuts.end(), [](const auto& p, const auto& q) { return p.first < q.first; });
        size_t from = 0;
        for (size_t k = 1; k < cuts.size(); ++k) {
            if (cuts[k].first - cuts[from].first <= slack) {
                if (k + 1 == cuts.size()) {
                    if (!pieces.empty() && pieces.back().curve == i) {
                        pieces.back().to = cuts[k].second;
                    }
                }
                continue;
            }
            const double t = 0.5 * (cuts[k].first + cuts[from].first);
            if (least < most && (t < least || t > most)) {
                from = k;
                continue;
            }
            P2 middle = o.a + normalized(o.b - o.a) * t;
            if (!o.line) {
                const double a = angleOf(o.a - o.c) + (o.ccw ? t : -t) / o.r;
                middle = o.c + P2{std::cos(a), std::sin(a)} * o.r;
            }
            // A little further from the outline: what closes at just this distance is closed.
            const P2 p = middle + perpendicular(heading(o, middle)) * (distance > 0.0 ? -nudge : nudge);
            bool clear = pointInPolygon(p, polygon) == (distance < 0.0);
            for (size_t j = 0; j < n && clear; ++j) {
                clear = distanceTo(source[j], p) >= wide + 0.5 * nudge &&
                        (points[j].empty() || j == i || (j + 1) % n == i || !pointInPolygon(p, points[j]));
            }
            const Piece piece{i, cuts[from].second, cuts[k].second};
            const bool twice = clear && std::any_of(pieces.begin(), pieces.end(), [&](const Piece& q) { // two sides on one line
                return length(q.from - piece.from) < 2.0 * slack && length(q.to - piece.to) < 2.0 * slack && drawn[q.curve].line == o.line &&
                       (o.line || (length(drawn[q.curve].c - o.c) < slack && drawn[q.curve].ccw == o.ccw));
            });
            if (clear && !twice) {
                pieces.push_back(piece);
            }
            from = k;
        }
    }
    const double near = 10.0 * slack;
    const std::vector<Piece> all = std::exchange(pieces, {});
    std::copy_if(all.begin(), all.end(), std::back_inserter(pieces), [&](const Piece& q) { // not the end of a strip whose sides are gone
        return length(q.to - q.from) >= 2.0 * nudge || std::any_of(all.begin(), all.end(), [&](const Piece& o) {
                   return &o != &q && (length(o.from - q.to) < near || length(o.to - q.from) < near);
               });
    });
    if (pieces.empty()) {
        return Offsets::None;
    }
    // One behind the other.
    std::vector<size_t> order{0};
    std::vector<bool> used(pieces.size(), false);
    used[0] = true;
    while (order.size() < pieces.size()) {
        const P2 end = pieces[order.back()].to;
        size_t best = pieces.size();
        for (size_t j = 0; j < pieces.size(); ++j) {
            if (!used[j] && length(pieces[j].from - end) < near && (best == pieces.size() || length(pieces[j].from - end) < length(pieces[best].from - end))) {
                best = j;
            }
        }
        if (best == pieces.size()) {
            break;
        }
        used[best] = true;
        order.push_back(best);
    }
    if (length(pieces[order.back()].to - pieces[order.front()].from) > near) {
        return Offsets::None; // not known whole
    }
    if (order.size() < pieces.size()) {
        return Offsets::None; // another outline beside it
    }
    const auto goesOn = [&](size_t a, size_t b) { // two pieces of one curve, or of two that came to lie on one line
        if (a == b) {
            return true;
        }
        const OffsetCurve &e = drawn[a], &f = drawn[b];
        return e.line && f.line && dot(e.b - e.a, f.b - f.a) > 0.0 && std::abs(cross(normalized(e.b - e.a), f.a - e.a)) < slack &&
               std::abs(cross(normalized(e.b - e.a), f.b - e.a)) < slack && (a + 1) % n != b;
    };
    std::vector<std::pair<size_t, P2>> sides;
    for (const size_t k : order) {
        if (!sides.empty() && goesOn(sides.back().first, pieces[k].curve)) {
            sides.back().second = pieces[k].to;
        } else {
            sides.emplace_back(pieces[k].curve, pieces[k].to);
        }
    }
    while (sides.size() > 1 && goesOn(sides.back().first, sides.front().first)) {
        sides.back().second = sides.front().second;
        sides.erase(sides.begin());
        if (sides.back().first > sides.front().first) {
            break;
        }
    }
    std::rotate(sides.begin(), std::min_element(sides.begin(), sides.end(), [](const auto& a, const auto& b) { return a.first < b.first; }),
                sides.end());
    keep.clear();
    ends.clear();
    for (const auto& [curve, end] : sides) {
        if (std::find(keep.begin(), keep.end(), curve) != keep.end()) {
            return Offsets::None;
        }
        keep.push_back(curve);
        ends.push_back(end);
    }
    return keep.size() < 2 ? Offsets::None : Offsets::Found;
}

} // namespace

std::vector<Id> offset(Sketch& s, const std::vector<Id>& curves, double distance, bool addDimensions) {
    const double tol = tolerance(s);
    std::vector<Id> lineArcs, circles, loops;
    for (Id id : curves) {
        if (const Curve* k = s.curve(id)) {
            (k->type == CurveType::Circle ? circles : hasEnds(*k) ? lineArcs : loops).push_back(id);
        }
    }
    std::vector<Id> created;
    // One distance for all of it: the first dimension, which the others go with.
    Id lead = 0;
    const auto addDistance = [&](Id source, Id copy) {
        Constraint* dim = s.constraint(s.addDimension(ConstraintType::Distance, {source, copy}));
        if (dim) {
            dim->with = lead;
            lead = lead ? lead : dim->id;
        }
        return dim;
    };
    for (Id id : loops) { // closed splines: outwards for a positive distance
        const Curve k = *s.curve(id);
        const BSpline b = *splineOf(s, k);
        std::vector<P2> pts;
        b.sample(8, pts);
        auto made = splineOffsetPoints(b, polygonArea(pts) < 0.0, distance);
        if (!made) {
            return {};
        }
        const Id n = s.addSpline(*made, true, 3, true);
        if (!n) {
            return {};
        }
        s.curve(n)->construction = k.construction;
        created.push_back(n);
    }
    for (Id id : circles) {
        const Curve k = *s.curve(id);
        const double r = k.radius + distance;
        if (r <= tol) {
            return {};
        }
        const P2 c = centerOf(s, k);
        const Id n = s.addCircle(c.x, c.y, r);
        s.curve(n)->construction = k.construction;
        s.addRelation(ConstraintType::Concentric, {id, n});
        if (addDimensions) {
            if (Constraint* dim = addDistance(id, n)) {
                dim->labelX = c.x + 0.8 * r;
                dim->labelY = c.y + 0.8 * r;
            }
        }
        created.push_back(n);
    }

    for (auto& [chain, closed] : chainsOf(s, lineArcs, tol)) {
        if (closed) { // run counter-clockwise so a positive distance goes outwards
            std::vector<P2> poly;
            for (const Step& st : chain) {
                const Curve& k = *s.curve(st.curve);
                const double end = parameterEnd(s, k);
                std::vector<P2> pts = piecePoints(s, k, st.reversed ? end : 0.0, st.reversed ? 0.0 : end);
                poly.insert(poly.end(), pts.begin(), pts.end() - 1);
            }
            if (polygonArea(poly) < 0.0) {
                std::reverse(chain.begin(), chain.end());
                for (Step& st : chain) {
                    st.reversed = !st.reversed;
                }
            }
        }
        std::vector<size_t> keep(chain.size());
        std::iota(keep.begin(), keep.end(), size_t{0});
        std::vector<OffsetCurve> before;
        for (const Step& st : chain) {
            before.push_back(asItIs(s, st));
        }
        const bool simple = !crosses(before, closed, tol);
        std::vector<P2> ends;
        const Offsets outline = closed && simple ? offsetOutline(s, chain, distance, tol, keep, ends) : Offsets::Unknown;
        if (outline == Offsets::None) {
            return {};
        }
        ChainOffset made = outline == Offsets::Found ? offsetOf(s, chain, keep, closed, distance, tol, &ends)
                                                     : offsetWithoutVanished(s, chain, keep, closed, distance, tol);
        if (!made.possible) {
            return {};
        }
        std::vector<OffsetCurve>& out = made.curves;
        const std::vector<bool>&joined = made.joined, &smooth = made.smooth;
        const size_t n = out.size();
        // Past a narrow neck the offset of one side crosses the other's: it would be several outlines.
        if (simple && (crosses(out, closed, tol) || (closed && (touchesItself(out, tol) || !isOffsetOf(out, before, distance, tol))))) {
            return {};
        }
        // Build the curves.
        std::vector<Step> kept;
        for (const size_t i : keep) {
            kept.push_back(chain[i]);
        }
        std::vector<Id> ids;
        std::vector<std::pair<Id, Id>> walkPoints; // (start, end) of each new curve
        for (size_t i = 0; i < n; ++i) {
            const OffsetCurve& o = out[i];
            Id id = 0;
            if (o.spline) {
                std::vector<P2> pts = o.pts;
                pts.front() = o.a;
                pts.back() = o.b;
                id = s.addSpline(pts, true, 3);
                if (!id) {
                    return {};
                }
                walkPoints.emplace_back(s.curve(id)->p1, s.curve(id)->p2);
            } else if (o.line) {
                id = s.addLine(o.a.x, o.a.y, o.b.x, o.b.y);
                walkPoints.emplace_back(s.curve(id)->p1, s.curve(id)->p2);
            } else {
                id = o.ccw ? s.addArc(o.c.x, o.c.y, o.a.x, o.a.y, o.b.x, o.b.y) : s.addArc(o.c.x, o.c.y, o.b.x, o.b.y, o.a.x, o.a.y);
                const Curve& k = *s.curve(id);
                walkPoints.emplace_back(o.ccw ? k.p1 : k.p2, o.ccw ? k.p2 : k.p1);
            }
            s.curve(id)->construction = s.curve(kept[i].curve)->construction;
            ids.push_back(id);
        }
        for (size_t i = 0; i < n; ++i) {
            if (joined[i]) {
                s.addRelation(ConstraintType::Coincident, {walkPoints[i].second, walkPoints[(i + 1) % n].first});
            }
        }
        for (size_t i = 0; i < n; ++i) {
            const Id source = kept[i].curve;
            if (out[i].spline) {
                continue; // nothing holds a stand-in for a spline's offset to it
            }
            if (out[i].line) {
                s.addRelation(ConstraintType::Parallel, {source, ids[i]});
                if (addDimensions) {
                    if (Constraint* dim = addDistance(source, ids[i])) {
                        const P2 a = pointOf(s, s.curve(source)->p1);
                        const P2 mid = (out[i].a + out[i].b) * 0.5;
                        const P2 label = (a + mid) * 0.5;
                        dim->labelX = label.x;
                        dim->labelY = label.y;
                    }
                }
                continue;
            }
            // An arc between two lines it was tangent to stays tangent to both, which leaves it one way
            // to go: that is held to the source (concentric would say the rest twice). Next to one such
            // line it is concentric and tangent to that line; otherwise concentric at the distance.
            const size_t prev = (i + n - 1) % n;
            const bool prevJoint = (i > 0 || closed) && smooth[prev] && out[prev].line && !out[prev].spline;
            const bool nextJoint = (i + 1 < n || closed) && smooth[i] && out[(i + 1) % n].line && !out[(i + 1) % n].spline;
            Constraint level;
            level.type = ConstraintType::Concentric;
            level.refs = {source, ids[i]};
            level.variant = prevJoint && nextJoint ? 1 : 0;
            s.addConstraint(level);
            if (prevJoint) {
                s.addRelation(ConstraintType::Tangent, {ids[prev], ids[i]});
            }
            if (nextJoint) {
                s.addRelation(ConstraintType::Tangent, {ids[(i + 1) % n], ids[i]});
            }
            if (!prevJoint && !nextJoint && addDimensions) {
                if (Constraint* dim = addDistance(source, ids[i])) {
                    const P2 label = out[i].c + normalized((out[i].a + out[i].b) * 0.5 - out[i].c) * (out[i].r * 1.3);
                    dim->labelX = label.x;
                    dim->labelY = label.y;
                }
            }
        }
        created.insert(created.end(), ids.begin(), ids.end());
    }
    return created;
}

// --- Mirror -------------------------------------------------------------------------------------

std::vector<Id> mirror(Sketch& s, const std::vector<Id>& items, Id axisId) {
    const Curve* axisCurve = s.curve(axisId);
    if (!axisCurve || axisCurve->type != CurveType::Line) {
        return {};
    }
    const double tol = tolerance(s);
    const P2 a = pointOf(s, axisCurve->p1), b = pointOf(s, axisCurve->p2);
    auto m = [&](P2 p) { return reflect(p, a, b); };
    auto onAxis = [&](P2 p) { return length(m(p) - p) < tol; };
    // Hold a copied point to its original: symmetric about the axis, or the same point on it.
    auto hold = [&](Id original, Id copy) {
        if (onAxis(pointOf(s, original))) {
            s.addRelation(ConstraintType::Coincident, {original, copy});
        } else {
            s.addRelation(ConstraintType::Symmetric, {original, copy, axisId});
        }
    };
    std::vector<Id> out;
    for (Id id : items) {
        if (id == axisId) {
            continue;
        }
        if (const Point* p = s.point(id); p && p->owner == 0 && id != s.origin()) {
            const P2 q = m({p->x, p->y});
            const Id copy = s.addPoint(q.x, q.y);
            s.point(copy)->construction = s.point(id)->construction;
            hold(id, copy);
            out.push_back(copy);
            continue;
        }
        const Curve* found = s.curve(id);
        if (!found) {
            continue;
        }
        const Curve k = *found;
        Id copy = 0;
        switch (k.type) {
        case CurveType::Line: {
            const P2 p = m(pointOf(s, k.p1)), q = m(pointOf(s, k.p2));
            copy = s.addLine(p.x, p.y, q.x, q.y);
            hold(k.p1, s.curve(copy)->p1);
            hold(k.p2, s.curve(copy)->p2);
            break;
        }
        case CurveType::Circle: {
            const P2 c = m(centerOf(s, k));
            copy = s.addCircle(c.x, c.y, k.radius);
            hold(k.center, s.curve(copy)->center);
            s.addRelation(ConstraintType::Equal, {id, copy});
            break;
        }
        case CurveType::Arc: {
            // Mirroring reverses the direction: the copy runs from the image of the end to the
            // image of the start.
            const P2 c = m(centerOf(s, k)), p = m(pointOf(s, k.p2)), q = m(pointOf(s, k.p1));
            copy = s.addArc(c.x, c.y, p.x, p.y, q.x, q.y);
            const Curve n = *s.curve(copy);
            hold(k.center, n.center);
            hold(k.p2, n.p1);
            // The copy's end already lies on its circle; only its side of the axis is left to hold.
            Constraint side;
            side.type = ConstraintType::Symmetric;
            side.refs = {k.p1, n.p2, axisId};
            side.variant = 1;
            s.addConstraint(side);
            break;
        }
        case CurveType::Spline: {
            std::vector<P2> pts;
            for (Id p : k.points) {
                pts.push_back(m(pointOf(s, p)));
            }
            copy = s.addSpline(pts, k.fit, k.degree, k.closed);
            if (!copy) {
                continue;
            }
            s.curve(copy)->knots = k.knots;
            const std::vector<Id> made = s.curve(copy)->points;
            for (size_t i = 0; i < made.size(); ++i) {
                hold(k.points[i], made[i]);
            }
            for (const bool atEnd : {false, true}) {
                if (const Id h = atEnd ? k.endHandle : k.startHandle) {
                    const Id n = s.addHandle(copy, atEnd);
                    movePoint(s, n, m(pointOf(s, h)));
                    hold(h, n);
                }
            }
            break;
        }
        case CurveType::Ellipse: {
            // Mirroring reverses the direction: the copy runs from the image of the end to the image
            // of the start.
            const P2 ce = m(centerOf(s, k)), major = m(pointOf(s, k.points[0])), minor = m(pointOf(s, k.points[1]));
            std::optional<P2> from, to;
            if (hasEnds(k)) {
                from = m(pointOf(s, k.p2));
                to = m(pointOf(s, k.p1));
            }
            copy = s.addEllipse(ce, major, length(minor - ce), from ? &*from : nullptr, to ? &*to : nullptr);
            if (!copy) {
                continue;
            }
            const Curve n = *s.curve(copy);
            movePoint(s, n.points[1], minor); // the minor half axis on the mirrored side
            hold(k.center, n.center);
            // One half axis held whole, the other only to its side of the axis (the right angle
            // between them does the rest): whichever stays well defined as the ellipse turns.
            const P2 along = normalized(b - a); // the mirror line's ends, read before anything was added
            const bool majorAlong = std::abs(dot(normalized(pointOf(s, k.points[0]) - centerOf(s, k)), along)) > std::sqrt(0.5);
            auto side = [&](Id original, Id image) {
                Constraint held;
                held.type = ConstraintType::Symmetric;
                held.refs = {original, image, axisId};
                held.variant = 1;
                s.addConstraint(held);
            };
            hold(k.points[majorAlong ? 1 : 0], n.points[majorAlong ? 1 : 0]);
            side(k.points[majorAlong ? 0 : 1], n.points[majorAlong ? 0 : 1]);
            if (hasEnds(k)) { // the ends already lie on the ellipse
                side(k.p2, n.p1);
                side(k.p1, n.p2);
            }
            break;
        }
        case CurveType::Conic: {
            copy = s.addConic(m(pointOf(s, k.p1)), m(pointOf(s, k.points[0])), m(pointOf(s, k.p2)), k.rho);
            if (!copy) {
                continue;
            }
            const Curve n = *s.curve(copy);
            hold(k.p1, n.p1);
            hold(k.points[0], n.points[0]);
            hold(k.p2, n.p2);
            break;
        }
        }
        s.curve(copy)->construction = k.construction;
        out.push_back(copy);
    }
    return out;
}

// --- Regions -------------------------------------------------------------------------------------

namespace {

// Where a curve starts, ends or changes: the ends of a line or arc, and of every span of a freeform curve,
// with its straight stretches.
struct Marks {
    std::vector<P2> at;
    std::vector<std::pair<P2, P2>> straight;
};

Marks marksOf(const Sketch& s, const Curve& k, double tol) {
    Marks out;
    if (!isFreeform(k)) {
        if (hasEnds(k)) {
            out.at = {pointAt(s, k, 0.0), pointAt(s, k, parameterEnd(s, k))};
        }
        return out;
    }
    const auto b = splineOf(s, k);
    std::vector<double> knots;
    for (const double t : b->knots) {
        if (t >= b->first() && t <= b->last() && (knots.empty() || t > knots.back())) {
            knots.push_back(t);
        }
    }
    for (const double t : knots) {
        out.at.push_back(b->at(t));
    }
    for (size_t i = 0; i + 1 < knots.size(); ++i) {
        const P2 from = out.at[i], to = out.at[i + 1];
        const double len = length(to - from);
        bool straight = len > tol;
        for (int n = 1; n < 4 && straight; ++n) {
            const P2 p = b->at(knots[i] + (knots[i + 1] - knots[i]) * n / 4.0);
            straight = std::abs(cross(p - from, to - from)) <= tol * len && dot(p - from, to - from) > 0.0;
        }
        if (straight) {
            out.straight.emplace_back(from, to);
        }
    }
    return out;
}

bool isOnStretch(P2 p, P2 a, P2 b, double tol) {
    const P2 d = b - a;
    const double len = length(d);
    return len > 0.0 && std::abs(cross(p - a, d)) <= tol * len && dot(p - a, d) >= -tol * len && dot(p - b, d) <= tol * len;
}

// Is a mark of one curve on another? Of a freeform curve only the marks and the straight stretches count:
// two of them run together there, or all along.
bool isOn(const Sketch& s, const Curve& k, const Marks& marks, P2 p, double tol) {
    switch (k.type) {
    case CurveType::Line: return isOnStretch(p, pointOf(s, k.p1), pointOf(s, k.p2), tol);
    case CurveType::Arc:
    case CurveType::Circle:
        return std::abs(length(p - centerOf(s, k)) - radiusOf(s, k)) <= tol && within(s, k, p, tol);
    case CurveType::Spline:
    case CurveType::Ellipse:
    case CurveType::Conic:
        return std::any_of(marks.at.begin(), marks.at.end(), [&](P2 q) { return length(q - p) <= tol; }) ||
               std::any_of(marks.straight.begin(), marks.straight.end(),
                           [&](const auto& run) { return isOnStretch(p, run.first, run.second, tol); });
    }
    return false;
}

// Two lines that run along each other: where their directions cross says nothing.
bool alongEachOther(const Sketch& s, const Curve& a, const Curve& b, double tol) {
    if (a.type != CurveType::Line || b.type != CurveType::Line) {
        return false;
    }
    const auto near = [&](const Curve& line, const Curve& to) {
        const P2 o = pointOf(s, to.p1), u = normalized(pointOf(s, to.p2) - o);
        return std::abs(cross(pointOf(s, line.p1) - o, u)) <= tol && std::abs(cross(pointOf(s, line.p2) - o, u)) <= tol;
    };
    return near(a, b) || near(b, a);
}

} // namespace

Contours findRegions(const Sketch& s) {
    const double tol = tolerance(s);
    const std::vector<Box> boxes = boxesOf(s, tol);
    Contours result;
    std::vector<Marks> marks;
    marks.reserve(s.curves().size());
    for (const Curve& k : s.curves()) {
        marks.push_back(k.construction ? Marks{} : marksOf(s, k, tol));
    }
    // Where curve `n` has to be cut for the others: where they cross it, and where they start or stop to
    // run along it.
    const auto cutsOf = [&](size_t n) {
        const Curve& k = s.curves()[n];
        std::vector<double> out;
        const auto cut = [&](P2 p) { out.push_back(normalizeArc(s, k, parameterOf(s, k, p))); };
        for (size_t i = 0; i < s.curves().size(); ++i) {
            const Curve& o = s.curves()[i];
            if (i == n || o.construction || !boxes[n].overlaps(boxes[i])) {
                continue;
            }
            if (!alongEachOther(s, k, o, tol)) {
                for (const P2& p : meetingPoints(s, k, o, false, tol)) {
                    cut(p);
                }
            }
            for (const P2& p : marks[i].at) {
                if (boxes[n].contains(p) && isOn(s, k, marks[n], p, tol)) {
                    cut(p);
                }
            }
            for (const P2& p : marks[n].at) {
                if (isFreeform(k) && boxes[i].contains(p) && isOn(s, o, marks[i], p, tol)) {
                    cut(p);
                }
            }
        }
        return out;
    };

    struct Edge {
        Piece piece;
        int from = -1, to = -1;
        bool alive = true;
    };
    Nodes grid(tol * 10.0);
    const std::vector<P2>& nodes = grid.points();
    std::set<Id> letters; // curves of texts, whose fonts may cross themselves on purpose
    for (const Text& t : s.texts()) {
        letters.insert(t.curves.begin(), t.curves.end());
    }
    std::vector<Edge> edges;
    std::vector<Loop> loneCircles; // circles crossing nothing: closed by themselves
    std::vector<const Curve*> circles;

    for (size_t n = 0; n < s.curves().size(); ++n) {
        const Curve& k = s.curves()[n];
        if (k.construction) {
            continue;
        }
        // A circle on top of another counts once: drawn twice, or patterned through 359.9999999 degrees,
        // which would leave slivers and no whole circle.
        if (k.type == CurveType::Circle) {
            const P2 centre = pointOf(s, k.center);
            if (std::any_of(circles.begin(), circles.end(), [&](const Curve* o) {
                    const double off = length(pointOf(s, o->center) - centre) + std::abs(o->radius - k.radius);
                    return off < 10.0 * tol;
                })) {
                continue;
            }
            circles.push_back(&k);
        }
        std::vector<double> ts = cutsOf(n);
        if (!letters.contains(k.id)) {
            const std::vector<double> own = selfCrossings(s, k, tol);
            ts.insert(ts.end(), own.begin(), own.end());
        }
        const double end = parameterEnd(s, k);
        const bool loop = !hasEnds(k); // a circle or closed spline
        if (!loop) {
            ts.push_back(0.0);
            ts.push_back(end);
        }
        for (double& t : ts) {
            t = loop ? t : std::clamp(t, 0.0, end);
        }
        std::sort(ts.begin(), ts.end());
        std::vector<double> cuts;
        const double apart = 0.02 * end; // one place that the curve comes back to is two cuts
        for (double t : ts) {
            if (cuts.empty() || t - cuts.back() > apart || length(pointAt(s, k, t) - pointAt(s, k, cuts.back())) > tol) {
                cuts.push_back(t);
            }
        }
        if (loop) {
            if (cuts.empty()) {
                Loop lone;
                lone.pieces.push_back({k.id, 0.0, end, pointAt(s, k, 0.0), pointAt(s, k, 0.0)});
                lone.polygon = piecePoints(s, k, 0.0, end);
                lone.polygon.pop_back();
                lone.area = polygonArea(lone.polygon);
                loneCircles.push_back(std::move(lone));
                continue;
            }
            if (cuts.size() > 1 && cuts.front() + end - cuts.back() <= apart &&
                length(pointAt(s, k, cuts.front()) - pointAt(s, k, cuts.back())) <= tol) {
                cuts.pop_back();
            }
            cuts.push_back(cuts.front() + end);
        }
        for (size_t i = 0; i + 1 < cuts.size(); ++i) {
            Edge e;
            e.piece = {k.id, cuts[i], cuts[i + 1], pointAt(s, k, cuts[i]), pointAt(s, k, cuts[i + 1])};
            e.from = grid.at(e.piece.start);
            e.to = grid.at(e.piece.end);
            edges.push_back(e);
        }
    }

    // Curves that run along each other bound what is beside them once: of two pieces between the same nodes
    // and on top of each other one stays, rather a drawn curve's than a letter's.
    {
        std::map<std::pair<int, int>, std::vector<size_t>> between;
        for (size_t i = 0; i < edges.size(); ++i) {
            between[std::minmax(edges[i].from, edges[i].to)].push_back(i);
        }
        const auto pointOn = [&](const Piece& p, double part) { return pointAt(s, *s.curve(p.curve), p.t0 + (p.t1 - p.t0) * part); };
        const auto onTop = [&](const Piece& a, const Piece& b) {
            const Curve& k = *s.curve(b.curve);
            const double end = parameterEnd(s, k), slack = 1e-6 * end;
            for (const double part : {0.5, 0.21}) {
                const P2 p = pointOn(a, part);
                const double t = parameterOf(s, k, p);
                if (length(pointAt(s, k, t) - p) > 10.0 * tol ||
                    !((t > b.t0 - slack && t < b.t1 + slack) || (!hasEnds(k) && t + end > b.t0 - slack && t + end < b.t1 + slack))) {
                    return false;
                }
            }
            return true;
        };
        std::vector<bool> twice(edges.size(), false);
        for (const auto& [ends, list] : between) {
            for (size_t i = 0; i < list.size(); ++i) {
                for (size_t j = i + 1; j < list.size() && !twice[list[i]]; ++j) {
                    const Piece &a = edges[list[i]].piece, &b = edges[list[j]].piece;
                    if (!twice[list[j]] && a.curve != b.curve && onTop(a, b)) {
                        twice[letters.contains(a.curve) && !letters.contains(b.curve) ? list[i] : list[j]] = true;
                    }
                }
            }
        }
        size_t kept = 0;
        for (size_t i = 0; i < edges.size(); ++i) {
            if (!twice[i]) {
                edges[kept++] = edges[i];
            }
        }
        edges.resize(kept);
    }

    // Dangling pieces cannot bound anything: remove them, remembering the open ends.
    std::vector<int> degree(nodes.size(), 0);
    for (const Edge& e : edges) {
        ++degree[static_cast<size_t>(e.from)];
        ++degree[static_cast<size_t>(e.to)];
    }
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (degree[i] == 1) {
            result.openEnds.push_back(nodes[i]);
        }
    }
    std::vector<std::vector<size_t>> edgesAt(nodes.size());
    for (size_t i = 0; i < edges.size(); ++i) {
        if (edges[i].from != edges[i].to) {
            edgesAt[static_cast<size_t>(edges[i].from)].push_back(i);
            edgesAt[static_cast<size_t>(edges[i].to)].push_back(i);
        }
    }
    std::vector<int> ends;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (degree[i] == 1) {
            ends.push_back(static_cast<int>(i));
        }
    }
    while (!ends.empty()) {
        const int node = ends.back();
        ends.pop_back();
        for (const size_t i : edgesAt[static_cast<size_t>(node)]) {
            Edge& e = edges[i];
            if (!e.alive || degree[static_cast<size_t>(node)] != 1) {
                continue;
            }
            e.alive = false;
            --degree[static_cast<size_t>(e.from)];
            --degree[static_cast<size_t>(e.to)];
            const int other = e.from == node ? e.to : e.from;
            if (degree[static_cast<size_t>(other)] == 1) {
                ends.push_back(other);
            }
        }
    }

    // Half-edges 2i (forward) and 2i+1 (backward), sorted counter-clockwise around each node by the
    // direction they leave in (a point a little way along, so tangent curves still sort apart).
    const size_t halfCount = edges.size() * 2;
    auto halfFrom = [&](size_t h) { return h % 2 == 0 ? edges[h / 2].from : edges[h / 2].to; };
    auto halfTo = [&](size_t h) { return h % 2 == 0 ? edges[h / 2].to : edges[h / 2].from; };
    auto halfPoints = [&](size_t h) {
        const Piece& p = edges[h / 2].piece;
        const Curve& k = *s.curve(p.curve);
        return h % 2 == 0 ? piecePoints(s, k, p.t0, p.t1) : piecePoints(s, k, p.t1, p.t0);
    };
    auto leaving = [&](size_t h) { return leavingAngle(s, h % 2 == 0 ? edges[h / 2].piece : turned(edges[h / 2].piece)); };
    std::vector<std::vector<size_t>> around(nodes.size());
    for (size_t h = 0; h < halfCount; ++h) {
        if (edges[h / 2].alive) {
            around[static_cast<size_t>(halfFrom(h))].push_back(h);
        }
    }
    std::vector<double> angle(halfCount, 0.0);
    for (size_t h = 0; h < halfCount; ++h) {
        if (edges[h / 2].alive) {
            angle[h] = leaving(h);
        }
    }
    for (auto& list : around) {
        std::sort(list.begin(), list.end(), [&](size_t a, size_t b) { return angle[a] < angle[b]; });
    }

    // Components (for telling islands from the regions around them).
    std::vector<int> parent(nodes.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto rootOf = [&parent](int i) {
        while (parent[static_cast<size_t>(i)] != i) {
            parent[static_cast<size_t>(i)] = parent[static_cast<size_t>(parent[static_cast<size_t>(i)])];
            i = parent[static_cast<size_t>(i)];
        }
        return i;
    };
    for (const Edge& e : edges) {
        if (e.alive) {
            parent[static_cast<size_t>(rootOf(e.from))] = rootOf(e.to);
        }
    }

    // Walk faces: keep the face on the left, taking the next edge clockwise at each node.
    std::vector<bool> used(halfCount, false);
    std::vector<std::pair<Loop, int>> loops; // loop, component
    for (size_t start = 0; start < halfCount; ++start) {
        if (used[start] || !edges[start / 2].alive) {
            continue;
        }
        Loop loop;
        size_t h = start;
        for (size_t guard = 0; guard <= halfCount && !used[h]; ++guard) {
            used[h] = true;
            const Edge& e = edges[h / 2];
            Piece piece = e.piece;
            if (h % 2 == 1) {
                std::swap(piece.t0, piece.t1);
                std::swap(piece.start, piece.end);
            }
            loop.pieces.push_back(piece);
            std::vector<P2> pts = halfPoints(h);
            loop.polygon.insert(loop.polygon.end(), pts.begin(), pts.end() - 1);
            const auto& list = around[static_cast<size_t>(halfTo(h))];
            const size_t twin = h ^ 1u;
            const auto it = std::find(list.begin(), list.end(), twin);
            if (it == list.end()) {
                break;
            }
            const size_t index = static_cast<size_t>(it - list.begin());
            h = list[(index + list.size() - 1) % list.size()];
        }
        loop.area = polygonArea(loop.polygon);
        loops.emplace_back(std::move(loop), rootOf(halfFrom(start)));
    }
    int nextComponent = static_cast<int>(nodes.size());
    for (Loop& c : loneCircles) {
        Loop outside = c;
        std::reverse(outside.polygon.begin(), outside.polygon.end());
        outside.area = -c.area;
        for (Piece& p : outside.pieces) {
            std::swap(p.t0, p.t1);
        }
        loops.emplace_back(std::move(c), nextComponent);
        loops.emplace_back(std::move(outside), nextComponent);
        ++nextComponent;
    }

    // Bounded faces are counter-clockwise; each component's outline is clockwise and becomes a hole
    // of the smallest face of another component that contains it.
    std::vector<size_t> faces;
    std::vector<Box> faceBoxes; // a point outside a face's box is outside the face
    for (size_t i = 0; i < loops.size(); ++i) {
        if (loops[i].first.area > tol * tol) {
            faces.push_back(i);
            faceBoxes.push_back(boxOf(loops[i].first.polygon));
        }
    }
    std::vector<std::vector<size_t>> holes(loops.size());
    for (size_t i = 0; i < loops.size(); ++i) {
        const auto& [loop, component] = loops[i];
        if (loop.area >= -tol * tol || loop.polygon.empty()) {
            continue;
        }
        size_t best = loops.size();
        const P2 at = loop.polygon.front();
        for (size_t k = 0; k < faces.size(); ++k) {
            const size_t f = faces[k];
            if (loops[f].second != component && faceBoxes[k].contains(at) && pointInPolygon(at, loops[f].first.polygon) &&
                (best == loops.size() || loops[f].first.area < loops[best].first.area)) {
                best = f;
            }
        }
        if (best < loops.size()) {
            holes[best].push_back(i);
        }
    }
    // Which outlines cross which, to tell the gaps between them from what is inside them. Outlines that
    // cross nothing leave none.
    std::map<int, std::vector<const Outline*>> crossing; // by component
    std::map<Id, int> componentOf;
    for (const Edge& e : edges) {
        if (e.alive) {
            componentOf[e.piece.curve] = rootOf(e.from);
        }
    }
    const std::vector<Outline> outlines = edges.empty() && letters.empty() ? std::vector<Outline>{} : closedOutlines(s, tol);
    std::set<Id> onOutlines;
    for (const Outline& o : outlines) {
        onOutlines.insert(o.curves.begin(), o.curves.end());
        for (const Id c : o.curves) { // the first may lie along another outline's
            if (const auto it = componentOf.find(c); it != componentOf.end()) {
                crossing[it->second].push_back(&o);
                break;
            }
        }
    }
    const auto isGap = [&](const Region& r, int component) {
        const auto around = crossing.find(component);
        if (r.ofLetters || r.inLetters || around == crossing.end() || around->second.size() < 2 ||
            !std::all_of(r.outer.pieces.begin(), r.outer.pieces.end(), [&](const Piece& p) { return onOutlines.contains(p.curve); })) {
            return false; // shut in by loose curves too: a space of its own
        }
        // Well inside: the outlines are polygons here, and may stray a little over the region's edge.
        const std::optional<P2> p = pointInside(r, {0.2, 0.1, 0.05, 0.02, 0.01, 1e-3, 1e-4});
        if (!p) {
            return false;
        }
        return std::none_of(around->second.begin(), around->second.end(),
                            [&](const Outline* o) { return o->text == 0 && windingNumber(*p, o->polygon) != 0; });
    };
    // Letters: a place is in a stroke if the contours of a text go round it, those of its holes backwards.
    std::vector<std::pair<const Outline*, Box>> contours;
    std::set<int> plain; // components with a curve that is not of a text
    for (const Outline& o : outlines) {
        if (o.text != 0) {
            contours.emplace_back(&o, boxOf(o.polygon));
        }
    }
    for (const auto& [loop, component] : loops) {
        if (std::any_of(loop.pieces.begin(), loop.pieces.end(), [&](const Piece& p) { return !letters.contains(p.curve); })) {
            plain.insert(component);
        }
    }
    const auto isInLetters = [&](const Region& r) {
        const std::optional<P2> p = contours.empty() ? std::nullopt : pointInside(r, {0.2, 0.1, 0.05, 0.02, 0.01, 1e-3, 1e-4});
        std::map<Id, int> turns; // by text
        for (const auto& [contour, box] : contours) {
            if (p && box.contains(*p)) {
                turns[contour->text] += windingNumber(*p, contour->polygon);
            }
        }
        return std::any_of(turns.begin(), turns.end(), [](const auto& t) { return t.second != 0; });
    };
    for (size_t f : faces) {
        Region r;
        r.outer = loops[f].first;
        r.area = r.outer.area;
        for (size_t h : holes[f]) {
            r.holes.push_back(loops[h].first);
            r.area += loops[h].first.area; // negative
        }
        r.inLetters = isInLetters(r);
        r.ofLetters = !plain.contains(loops[f].second);
        r.gap = isGap(r, loops[f].second);
        result.regions.push_back(std::move(r));
    }
    std::sort(result.regions.begin(), result.regions.end(), [](const Region& a, const Region& b) { return a.area > b.area; });
    return result;
}

bool regionContains(const Region& r, P2 p) {
    if (!pointInPolygon(p, r.outer.polygon)) {
        return false;
    }
    return std::none_of(r.holes.begin(), r.holes.end(), [p](const Loop& h) { return pointInPolygon(p, h.polygon); });
}

std::optional<P2> interiorPoint(const Region& r) { return pointInside(r, {1e-4, 1e-3, 1e-2}); }

std::vector<Region> joinedRegions(const Sketch& s, const Contours& contours, const std::vector<int>& chosen) {
    std::vector<Region> out;
    std::vector<size_t> list;
    for (const int i : chosen) {
        if (i >= 0 && static_cast<size_t>(i) < contours.regions.size() && std::find(list.begin(), list.end(), static_cast<size_t>(i)) == list.end()) {
            list.push_back(static_cast<size_t>(i));
        }
    }
    // Where a stretch of curve is walked both ways, the regions on both sides of it are chosen.
    using Key = std::tuple<Id, double, double>;
    const auto keyOf = [](const Piece& p) { return Key{p.curve, std::min(p.t0, p.t1), std::max(p.t0, p.t1)}; };
    std::map<Key, std::vector<size_t>> sides;
    const auto eachLoop = [&](size_t region, const auto& what) {
        what(contours.regions[region].outer);
        for (const Loop& hole : contours.regions[region].holes) {
            what(hole);
        }
    };
    for (size_t n = 0; n < list.size(); ++n) {
        eachLoop(list[n], [&](const Loop& loop) {
            for (const Piece& p : loop.pieces) {
                sides[keyOf(p)].push_back(n);
            }
        });
    }
    std::vector<size_t> parent(list.size());
    std::iota(parent.begin(), parent.end(), size_t{0});
    const auto rootOf = [&parent](size_t i) {
        while (parent[i] != i) {
            i = parent[i] = parent[parent[i]];
        }
        return i;
    };
    for (const auto& [key, regions] : sides) {
        for (size_t i = 1; i < regions.size(); ++i) {
            parent[rootOf(regions[i])] = rootOf(regions[0]);
        }
    }
    std::map<size_t, std::vector<size_t>> groups;
    for (size_t n = 0; n < list.size(); ++n) {
        groups[rootOf(n)].push_back(n);
    }
    for (size_t n = 0; n < list.size(); ++n) {
        const auto group = groups.find(n);
        if (group == groups.end()) {
            continue; // with the one its group goes by
        }
        if (group->second.size() == 1) {
            out.push_back(contours.regions[list[n]]);
            continue;
        }
        std::vector<Piece> pieces;
        for (const size_t member : group->second) {
            eachLoop(list[member], [&](const Loop& loop) {
                for (const Piece& p : loop.pieces) {
                    if (sides[keyOf(p)].size() == 1) {
                        pieces.push_back(p);
                    }
                }
            });
        }
        // Walk what is left as findRegions walks: the area on the left, and at a corner the next piece
        // clockwise from the way back, which keeps loops that touch in a point apart.
        Nodes nodes(tolerance(s) * 10.0);
        std::vector<int> from, to;
        for (const Piece& p : pieces) {
            from.push_back(nodes.at(p.start));
            to.push_back(nodes.at(p.end));
        }
        std::vector<std::vector<size_t>> leaving(nodes.points().size());
        for (size_t i = 0; i < pieces.size(); ++i) {
            leaving[static_cast<size_t>(from[i])].push_back(i);
        }
        std::vector<bool> used(pieces.size(), false);
        std::vector<Loop> loops;
        bool whole = true;
        for (size_t start = 0; start < pieces.size(); ++start) {
            if (used[start]) {
                continue;
            }
            Loop loop;
            size_t i = start;
            for (;;) {
                used[i] = true;
                const Piece& p = pieces[i];
                Piece* last = loop.pieces.empty() ? nullptr : &loop.pieces.back();
                const std::vector<P2> pts = piecePoints(s, *s.curve(p.curve), p.t0, p.t1);
                loop.polygon.insert(loop.polygon.end(), pts.begin(), pts.end() - 1);
                if (last && last->curve == p.curve && last->t1 == p.t0 && (last->t1 > last->t0) == (p.t1 > p.t0)) {
                    last->t1 = p.t1; // the same curve goes on where only a dropped boundary met it
                    last->end = p.end;
                } else {
                    loop.pieces.push_back(p);
                }
                const double back = leavingAngle(s, turned(p));
                size_t next = pieces.size();
                double least = 10.0;
                for (const size_t c : leaving[static_cast<size_t>(to[i])]) {
                    if (used[c] && c != start) {
                        continue;
                    }
                    double turn = back - leavingAngle(s, pieces[c]); // clockwise
                    while (turn <= 1e-9) {
                        turn += 2.0 * std::numbers::pi;
                    }
                    if (turn < least) {
                        least = turn;
                        next = c;
                    }
                }
                if (next == pieces.size()) {
                    whole = false;
                    break;
                }
                if (next == start) {
                    break;
                }
                i = next;
            }
            // The first and the last may be one stretch as well.
            if (loop.pieces.size() > 1) {
                Piece& first = loop.pieces.front();
                const Piece& last = loop.pieces.back();
                if (first.curve == last.curve && last.t1 == first.t0 && (last.t1 > last.t0) == (first.t1 > first.t0)) {
                    first.t0 = last.t0;
                    first.start = last.start;
                    loop.pieces.pop_back();
                }
            }
            loop.area = polygonArea(loop.polygon);
            loops.push_back(std::move(loop));
        }
        std::vector<Region> joined;
        for (Loop& loop : loops) {
            if (loop.area > 0.0) {
                Region r;
                r.area = loop.area;
                r.outer = std::move(loop);
                joined.push_back(std::move(r));
            }
        }
        for (Loop& loop : loops) {
            if (loop.area >= 0.0) {
                continue; // moved from, or nothing
            }
            Region* best = nullptr;
            const P2 at = (loop.polygon[0] + loop.polygon[1]) * 0.5;
            for (Region& r : joined) {
                if (pointInPolygon(at, r.outer.polygon) && (!best || r.outer.area < best->outer.area)) {
                    best = &r;
                }
            }
            if (!best) {
                whole = false;
                break;
            }
            best->area += loop.area;
            best->holes.push_back(std::move(loop));
        }
        if (whole) {
            out.insert(out.end(), std::make_move_iterator(joined.begin()), std::make_move_iterator(joined.end()));
        } else {
            for (const size_t member : group->second) {
                out.push_back(contours.regions[list[member]]);
            }
        }
    }
    return out;
}

// --- Sketch Doctor -------------------------------------------------------------------------------

const char* issueName(IssueKind kind) {
    switch (kind) {
    case IssueKind::Gap: return "Gap between ends";
    case IssueKind::OpenEnd: return "Open end";
    case IssueKind::ZeroLength: return "Zero-length entity";
    case IssueKind::Duplicate: return "Duplicate entity";
    case IssueKind::Overlap: return "Overlapping lines";
    case IssueKind::Crossing: return "Contours cross";
    case IssueKind::OverDefined: return "Over defined";
    }
    return "Issue";
}

std::vector<Issue> diagnose(const Sketch& s, double gap) {
    const double tol = tolerance(s);
    std::vector<Issue> out;
    std::vector<const Curve*> real;
    for (const Curve& k : s.curves()) {
        if (!k.construction) {
            real.push_back(&k);
        }
    }
    // Pairs whose boxes miss each other are neither duplicates nor overlaps, nor do they cross or
    // touch; only the others get the exact tests.
    std::vector<Box> boxes;
    boxes.reserve(real.size());
    for (const Curve* k : real) {
        boxes.push_back(boxOf(s, *k, 10.0 * tol));
    }

    // Tiny curves.
    std::vector<Id> tiny;
    for (const Curve* k : real) {
        double size = k->type == CurveType::Line ? length(pointOf(s, k->p2) - pointOf(s, k->p1))
                      : k->type == CurveType::Arc ? radiusOf(s, *k) * arcSweep(s, *k)
                                                   : k->radius;
        if (isFreeform(*k)) {
            const Box b = boxOf(tessellate(s, *k));
            size = length(b.hi - b.lo);
        }
        if (size < 1e3 * tol) {
            out.push_back({IssueKind::ZeroLength, {k->id}, midpointOf(s, *k), true});
            tiny.push_back(k->id);
        }
    }
    auto isTiny = [&tiny](Id id) { return std::find(tiny.begin(), tiny.end(), id) != tiny.end(); };

    // Duplicates and overlaps.
    std::vector<Id> duplicates;
    for (size_t i = 0; i < real.size(); ++i) {
        for (size_t j = i + 1; j < real.size(); ++j) {
            const Curve& a = *real[i];
            const Curve& b = *real[j];
            if (a.type != b.type || !boxes[i].overlaps(boxes[j]) || isTiny(a.id) || isTiny(b.id)) {
                continue;
            }
            auto same = [&](Id p, Id q) { return length(pointOf(s, p) - pointOf(s, q)) < 10.0 * tol; };
            bool duplicate = false;
            if (a.type == CurveType::Line) {
                duplicate = (same(a.p1, b.p1) && same(a.p2, b.p2)) || (same(a.p1, b.p2) && same(a.p2, b.p1));
                if (!duplicate && parallel(s, a, b, 1e-9) && distanceToCurve(s, b, pointOf(s, a.p1)) < 1e3 * tol) {
                    // Collinear: do they share more than a point?
                    const P2 o = pointOf(s, a.p1), u = normalized(pointOf(s, a.p2) - o);
                    const double a0 = 0.0, a1 = dot(pointOf(s, a.p2) - o, u);
                    const double b0 = dot(pointOf(s, b.p1) - o, u), b1 = dot(pointOf(s, b.p2) - o, u);
                    const double overlap = std::min(a1, std::max(b0, b1)) - std::max(a0, std::min(b0, b1));
                    // Only lines lying on the same carrier (not merely parallel nearby).
                    const bool sameCarrier = std::abs(cross(pointOf(s, b.p1) - o, u)) < 10.0 * tol;
                    if (sameCarrier && overlap > 10.0 * tol) {
                        out.push_back({IssueKind::Overlap, {a.id, b.id}, o + u * (std::max(a0, std::min(b0, b1)) + 0.5 * overlap), false});
                    }
                }
            } else if (a.type == CurveType::Circle) {
                duplicate = same(a.center, b.center) && std::abs(a.radius - b.radius) < 10.0 * tol;
            } else if (isFreeform(a)) {
                const auto pa = splineOf(s, a), pb = splineOf(s, b);
                duplicate = pa->closed == pb->closed && pa->degree == pb->degree && pa->poles.size() == pb->poles.size();
                std::vector<P2> qa, qb;
                if (duplicate) {
                    pa->sample(8, qa);
                    pb->sample(8, qb);
                }
                const bool forward = duplicate && qa.size() == qb.size() &&
                                     std::equal(qa.begin(), qa.end(), qb.begin(), [&](P2 x, P2 y) { return length(x - y) < 10.0 * tol; });
                const bool backward = duplicate && !forward && qa.size() == qb.size() &&
                                      std::equal(qa.begin(), qa.end(), qb.rbegin(), [&](P2 x, P2 y) { return length(x - y) < 10.0 * tol; });
                duplicate = forward || backward;
            } else {
                duplicate = same(a.center, b.center) && same(a.p1, b.p1) && same(a.p2, b.p2);
            }
            if (duplicate && std::find(duplicates.begin(), duplicates.end(), b.id) == duplicates.end()) {
                duplicates.push_back(b.id);
                out.push_back({IssueKind::Duplicate, {b.id, a.id}, midpointOf(s, b), true});
            }
        }
    }

    auto skipped = [&](Id id) {
        return isTiny(id) || std::find(duplicates.begin(), duplicates.end(), id) != duplicates.end();
    };
    // Ends that join nothing (another end, or a point along another curve), and gaps between them.
    struct End {
        Id point;
        P2 at;
    };
    std::vector<End> open;
    for (const Curve* k : real) {
        if (!hasEnds(*k) || skipped(k->id)) {
            continue;
        }
        for (Id e : {k->p1, k->p2}) {
            const P2 at = pointOf(s, e);
            const Box spot{at, at};
            bool joined = false;
            for (size_t j = 0; j < real.size() && !joined; ++j) {
                const Curve* o = real[j];
                joined = o != k && boxes[j].overlaps(spot) && !skipped(o->id) && distanceToCurve(s, *o, at) < 10.0 * tol;
            }
            if (!joined) {
                open.push_back({e, at});
            }
        }
    }
    std::vector<bool> paired(open.size(), false);
    for (size_t i = 0; i < open.size(); ++i) {
        if (paired[i]) {
            continue;
        }
        size_t best = open.size();
        double bestDistance = gap;
        for (size_t j = 0; j < open.size(); ++j) {
            if (j == i || paired[j] || s.point(open[j].point)->owner == s.point(open[i].point)->owner) {
                continue;
            }
            const double d = length(open[j].at - open[i].at);
            if (d <= bestDistance) {
                bestDistance = d;
                best = j;
            }
        }
        if (best < open.size()) {
            paired[i] = paired[best] = true;
            out.push_back({IssueKind::Gap, {open[i].point, open[best].point}, (open[i].at + open[best].at) * 0.5, true});
        }
    }
    for (size_t i = 0; i < open.size(); ++i) {
        if (!paired[i]) {
            out.push_back({IssueKind::OpenEnd, {open[i].point}, open[i].at, false});
        }
    }

    // Contours crossing each other away from their ends.
    for (size_t i = 0; i < real.size(); ++i) {
        for (size_t j = i + 1; j < real.size(); ++j) {
            if (!boxes[i].overlaps(boxes[j]) ||
                std::find(duplicates.begin(), duplicates.end(), real[j]->id) != duplicates.end()) {
                continue;
            }
            for (const P2& p : meetingPoints(s, *real[i], *real[j], false, tol)) {
                auto atEnd = [&](const Curve* k) {
                    return hasEnds(*k) &&
                           (length(pointOf(s, k->p1) - p) < 10.0 * tol || length(pointOf(s, k->p2) - p) < 10.0 * tol);
                };
                if (!atEnd(real[i]) && !atEnd(real[j])) {
                    out.push_back({IssueKind::Crossing, {real[i]->id, real[j]->id}, p, false});
                }
            }
        }
    }

    // Relations that cannot all hold, or say the same thing twice.
    Sketch trial = s;
    const SolveResult r = solve(trial);
    if (!r.conflicting.empty() || !r.redundant.empty()) {
        Issue issue;
        issue.kind = IssueKind::OverDefined;
        issue.ids = r.converged ? r.redundant : r.conflicting;
        issue.repairable = r.converged && !r.redundant.empty();
        if (!issue.ids.empty()) {
            if (const Constraint* c = s.constraint(issue.ids.front()); c && !c->refs.empty()) {
                const Id first = c->refs.front();
                issue.at = s.point(first) ? pointOf(s, first) : s.curve(first) ? midpointOf(s, *s.curve(first)) : P2{};
            }
        }
        out.push_back(issue);
    }
    return out;
}

bool repair(Sketch& s, const Issue& issue) {
    switch (issue.kind) {
    case IssueKind::Gap:
        return issue.ids.size() == 2 && s.addRelation(ConstraintType::Coincident, issue.ids) != 0;
    case IssueKind::ZeroLength:
    case IssueKind::Duplicate: return !issue.ids.empty() && s.remove(issue.ids.front());
    case IssueKind::OverDefined: {
        if (!issue.repairable) {
            return false;
        }
        bool any = false;
        for (Id id : issue.ids) {
            any = s.remove(id) || any;
        }
        return any;
    }
    case IssueKind::OpenEnd:
    case IssueKind::Overlap:
    case IssueKind::Crossing: return false;
    }
    return false;
}

std::vector<Id> addFoundRelations(Sketch& s, const RelationSearch& search) {
    const double tol = std::max(search.within, tolerance(s));
    auto usable = [&s](const Curve& k) { return !k.text && !s.copyOf(k.id); };
    // The relations the sketch has, by kind and references in any order: looked up for every
    // candidate, so a set rather than a pass over the list (which made large sketches quadratic).
    using Key = std::pair<ConstraintType, std::vector<Id>>;
    auto keyOf = [](ConstraintType type, std::vector<Id> refs) {
        std::sort(refs.begin(), refs.end());
        return Key{type, std::move(refs)};
    };
    std::set<Key> present;
    for (const Constraint& c : s.constraints()) {
        present.insert(keyOf(c.type, c.refs));
    }
    auto has = [&](ConstraintType type, std::vector<Id> refs) { return present.contains(keyOf(type, std::move(refs))); };
    std::vector<Id> added;
    auto relate = [&](ConstraintType type, std::vector<Id> refs) {
        if (!has(type, refs)) {
            const size_t before = s.constraints().size();
            if (const Id c = s.addRelation(type, std::move(refs))) {
                added.push_back(c);
            }
            // New ids come last; take whatever the relation brought with it too.
            for (size_t i = before; i < s.constraints().size(); ++i) {
                present.insert(keyOf(s.constraints()[i].type, s.constraints()[i].refs));
            }
        }
    };

    // Points held together already, by Coincident relations, count as one.
    std::map<Id, Id> parent;
    std::function<Id(Id)> root = [&](Id p) {
        auto it = parent.find(p);
        if (it == parent.end() || it->second == p) {
            return p;
        }
        return it->second = root(it->second);
    };
    auto unite = [&](Id a, Id b) { parent[root(a)] = root(b); };
    for (const Constraint& c : s.constraints()) {
        if (c.type == ConstraintType::Coincident && c.refs.size() == 2 && s.point(c.refs[0]) && s.point(c.refs[1])) {
            unite(c.refs[0], c.refs[1]);
        }
    }

    if (search.coincident) {
        // Curve ends, centres and sketch points that meet, nearest first; two centres are left to
        // Concentric.
        struct End {
            Id point;
            P2 at;
            bool centre;
        };
        std::vector<End> ends;
        for (const Point& p : s.points()) {
            if (p.owner == 0 && !s.copyOf(p.id)) {
                ends.push_back({p.id, {p.x, p.y}, false});
            }
        }
        for (const Curve& k : s.curves()) {
            if (!usable(k)) {
                continue;
            }
            for (Id e : {k.p1, k.p2}) {
                if (e) {
                    ends.push_back({e, pointOf(s, e), false});
                }
            }
            if (k.center) {
                ends.push_back({k.center, pointOf(s, k.center), true});
            }
        }
        std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) { return a.at.x < b.at.x; });
        std::vector<std::tuple<double, Id, Id>> pairs;
        for (size_t i = 0; i < ends.size(); ++i) {
            for (size_t j = i + 1; j < ends.size() && ends[j].at.x - ends[i].at.x <= tol; ++j) {
                const double d = length(ends[j].at - ends[i].at);
                if (d <= tol && !(ends[i].centre && ends[j].centre)) {
                    pairs.emplace_back(d, ends[i].point, ends[j].point);
                }
            }
        }
        std::sort(pairs.begin(), pairs.end());
        // The two ends of one curve are never joined, neither directly nor through other points: a short
        // line would shrink to nothing.
        std::vector<std::pair<Id, Id>> close;
        for (const Curve& k : s.curves()) {
            if (k.p1 && k.p2 && length(pointOf(s, k.p2) - pointOf(s, k.p1)) <= 100.0 * tol) {
                close.emplace_back(k.p1, k.p2);
            }
        }
        const auto wouldClose = [&](Id a, Id b) {
            return std::any_of(close.begin(), close.end(), [&](const auto& ends) {
                const Id p = root(ends.first), q = root(ends.second);
                return (p == root(a) && q == root(b)) || (p == root(b) && q == root(a));
            });
        };
        for (const auto& [d, a, b] : pairs) {
            const bool fixedA = a == s.origin(), fixedB = b == s.origin();
            if (root(a) != root(b) && !(fixedA && fixedB) && !wouldClose(a, b)) {
                relate(ConstraintType::Coincident, {a, b});
                unite(a, b);
            }
        }
    }

    for (const Curve& k : s.curves()) {
        if (!usable(k) || k.type != CurveType::Line) {
            continue;
        }
        const P2 d = pointOf(s, k.p2) - pointOf(s, k.p1);
        const bool level = search.horizontal && std::abs(d.y) <= tol && std::abs(d.x) > tol;
        const bool upright = search.vertical && std::abs(d.x) <= tol && std::abs(d.y) > tol;
        if (level && !has(ConstraintType::Horizontal, {k.p1, k.p2})) {
            relate(ConstraintType::Horizontal, {k.id});
        } else if (upright && !has(ConstraintType::Vertical, {k.p1, k.p2})) {
            relate(ConstraintType::Vertical, {k.id});
        }
    }

    // Lines and arcs that meet: smoothly if their directions there differ by less than `tol` over
    // the shorter one's length.
    if (search.tangent) {
        struct Tip {
            Id curve, point;
            P2 heading;
            double size;
        };
        std::vector<Tip> tips;
        for (const Curve& k : s.curves()) {
            if (!usable(k) || (k.type != CurveType::Line && k.type != CurveType::Arc)) {
                continue;
            }
            const double end = parameterEnd(s, k);
            const double size = k.type == CurveType::Line ? length(pointOf(s, k.p2) - pointOf(s, k.p1)) : radiusOf(s, k) * end;
            tips.push_back({k.id, k.p1, normalized(tangentAt(s, k, 0.0)), size});
            tips.push_back({k.id, k.p2, normalized(tangentAt(s, k, end)), size});
        }
        std::map<Id, std::vector<size_t>> at;
        for (size_t i = 0; i < tips.size(); ++i) {
            at[root(tips[i].point)].push_back(i);
        }
        for (const auto& [where, list] : at) {
            for (size_t x = 0; x < list.size(); ++x) {
                for (size_t y = x + 1; y < list.size(); ++y) {
                    const Tip& a = tips[list[x]];
                    const Tip& b = tips[list[y]];
                    const Curve& ka = *s.curve(a.curve);
                    const Curve& kb = *s.curve(b.curve);
                    if (a.curve == b.curve || (ka.type == CurveType::Line && kb.type == CurveType::Line)) {
                        continue;
                    }
                    const double off = std::abs(cross(a.heading, b.heading)) * std::min(a.size, b.size);
                    if (off <= tol && !has(ConstraintType::Tangent, {a.curve, b.curve})) {
                        relate(ConstraintType::Tangent, {a.curve, b.curve});
                    }
                }
            }
        }
    }

    if (search.concentric) {
        std::vector<const Curve*> round;
        for (const Curve& k : s.curves()) {
            if (usable(k) && isRound(k)) {
                round.push_back(&k);
            }
        }
        for (size_t i = 0; i < round.size(); ++i) {
            for (size_t j = i + 1; j < round.size(); ++j) {
                const Id a = round[i]->center, b = round[j]->center;
                if (root(a) != root(b) && length(pointOf(s, a) - pointOf(s, b)) <= tol) {
                    relate(ConstraintType::Concentric, {round[i]->id, round[j]->id});
                    unite(a, b);
                }
            }
        }
    }

    // What the others already imply goes again; so does what cannot hold with the rest.
    for (int pass = 0; pass < 4 && !added.empty(); ++pass) {
        const SolveResult r = solve(s);
        std::vector<Id> drop;
        for (Id c : r.converged ? r.redundant : r.conflicting) {
            if (std::find(added.begin(), added.end(), c) != added.end()) {
                drop.push_back(c);
            }
        }
        if (drop.empty()) {
            break;
        }
        if (!r.converged) {
            drop.resize(1); // one at a time: the rest may hold without it
        }
        for (Id c : drop) {
            s.remove(c);
            std::erase(added, c);
        }
    }
    return added;
}

} // namespace bl::sketch
