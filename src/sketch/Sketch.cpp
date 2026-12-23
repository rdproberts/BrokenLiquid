#include "sketch/Sketch.h"

#include "sketch/Geometry.h"
#include "sketch/Spline.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>

namespace bl::sketch {

bool isDimension(ConstraintType type) {
    switch (type) {
    case ConstraintType::Distance:
    case ConstraintType::HorizontalDistance:
    case ConstraintType::VerticalDistance:
    case ConstraintType::Angle:
    case ConstraintType::Radius:
    case ConstraintType::Diameter: return true;
    default: return false;
    }
}

const char* typeName(ConstraintType type) {
    switch (type) {
    case ConstraintType::Coincident: return "Coincident";
    case ConstraintType::Horizontal: return "Horizontal";
    case ConstraintType::Vertical: return "Vertical";
    case ConstraintType::Parallel: return "Parallel";
    case ConstraintType::Perpendicular: return "Perpendicular";
    case ConstraintType::Collinear: return "Collinear";
    case ConstraintType::Equal: return "Equal";
    case ConstraintType::Tangent: return "Tangent";
    case ConstraintType::Concentric: return "Concentric";
    case ConstraintType::Curvature: return "Curvature";
    case ConstraintType::Midpoint: return "Midpoint";
    case ConstraintType::PointOnCurve: return "On Curve";
    case ConstraintType::Symmetric: return "Symmetric";
    case ConstraintType::Fix: return "Fix";
    case ConstraintType::Distance: return "Distance";
    case ConstraintType::HorizontalDistance: return "Horizontal Distance";
    case ConstraintType::VerticalDistance: return "Vertical Distance";
    case ConstraintType::Angle: return "Angle";
    case ConstraintType::Radius: return "Radius";
    case ConstraintType::Diameter: return "Diameter";
    }
    return "Relation";
}

namespace {
// Name counters: one per curve type, one for points, one for all dimensions, one per relation type.
constexpr int kPointKind = 100;
constexpr int kDimensionKind = 101;
constexpr int kTextKind = 102;
constexpr int kLinearPatternKind = 103;
constexpr int kCircularPatternKind = 104;
int curveKind(CurveType type) { return 200 + static_cast<int>(type); }

// What a pattern can copy: curves other than letters, and sketch points other than the origin.
bool copyable(const Sketch& s, Id id) {
    if (const Curve* c = s.curve(id)) {
        return !c->text;
    }
    const Point* p = s.point(id);
    return p && p->owner == 0 && id != s.origin();
}

// A linear pattern's direction: along its line, from the first point to the second, or at its angle.
P2 patternDirection(const Sketch& s, Id along, double angle) {
    if (const Curve* k = along ? s.curve(along) : nullptr; k && k->type == CurveType::Line) {
        const Point* a = s.point(k->p1);
        const Point* b = s.point(k->p2);
        if (a && b && (a->x != b->x || a->y != b->y)) {
            return normalized(P2{b->x - a->x, b->y - a->y});
        }
    }
    return {std::cos(angle), std::sin(angle)};
}

// Whether a copy is still the same kind of thing as its seed, so the solver can hold one to the other
// point for point.
bool sameShape(const Sketch& s, Id seed, Id copy) {
    const Curve* a = s.curve(seed);
    const Curve* b = s.curve(copy);
    if (!a || !b) {
        const Point* p = s.point(seed);
        const Point* q = s.point(copy);
        return !a && !b && p && q && q->owner == 0;
    }
    return a->type == b->type && a->fit == b->fit && a->closed == b->closed && a->degree == b->degree &&
           a->knots == b->knots && a->points.size() == b->points.size() && (a->p1 != 0) == (b->p1 != 0) &&
           (a->startHandle != 0) == (b->startHandle != 0) && (a->endHandle != 0) == (b->endHandle != 0) && !b->text;
}
} // namespace

double patternStep(const Pattern& p) {
    if (p.kind != PatternKind::Circular || p.count < 2) {
        return 0.0;
    }
    const bool whole = std::abs(p.sweep) >= 2.0 * std::numbers::pi - 1e-9;
    return p.sweep / (whole ? p.count : p.count - 1);
}

std::vector<Id> pointsOf(const Curve& c) {
    std::vector<Id> out;
    auto add = [&out](Id id) {
        if (id && std::find(out.begin(), out.end(), id) == out.end()) {
            out.push_back(id);
        }
    };
    add(c.center);
    add(c.p1);
    add(c.p2);
    for (Id p : c.points) {
        add(p);
    }
    add(c.startHandle);
    add(c.endHandle);
    return out;
}

Sketch::Sketch() {
    m_origin = addPoint(0.0, 0.0);
    m_points.back().fixed = true;
    m_points.back().number = 0;
    m_counters.clear();
}

Id Sketch::addPoint(double x, double y) {
    Point p;
    p.id = m_next++;
    p.number = nextNumber(kPointKind);
    p.x = x;
    p.y = y;
    m_points.push_back(p);
    return p.id;
}

Id Sketch::addLine(double x1, double y1, double x2, double y2) {
    Curve c;
    c.id = m_next++;
    c.type = CurveType::Line;
    c.number = nextNumber(curveKind(c.type));
    c.p1 = addPoint(x1, y1);
    c.p2 = addPoint(x2, y2);
    point(c.p1)->owner = c.id;
    point(c.p2)->owner = c.id;
    m_curves.push_back(c);
    return c.id;
}

Id Sketch::addCircle(double cx, double cy, double r) {
    Curve c;
    c.id = m_next++;
    c.type = CurveType::Circle;
    c.number = nextNumber(curveKind(c.type));
    c.center = addPoint(cx, cy);
    point(c.center)->owner = c.id;
    c.radius = r;
    m_curves.push_back(c);
    return c.id;
}

Id Sketch::addArc(double cx, double cy, double sx, double sy, double ex, double ey) {
    const double r = std::hypot(sx - cx, sy - cy);
    const double a = std::atan2(ey - cy, ex - cx);
    Curve c;
    c.id = m_next++;
    c.type = CurveType::Arc;
    c.number = nextNumber(curveKind(c.type));
    c.center = addPoint(cx, cy);
    c.p1 = addPoint(sx, sy);
    c.p2 = addPoint(cx + r * std::cos(a), cy + r * std::sin(a));
    for (Id p : {c.center, c.p1, c.p2}) {
        point(p)->owner = c.id;
    }
    m_curves.push_back(c);
    return c.id;
}

Id Sketch::addSpline(const std::vector<P2>& points, bool fit, int degree, bool closed) {
    if (points.size() < (closed ? 3u : 2u)) {
        return 0;
    }
    for (const P2& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            return 0;
        }
    }
    Curve c;
    c.id = m_next++;
    c.type = CurveType::Spline;
    c.number = nextNumber(curveKind(c.type));
    c.fit = fit;
    c.closed = closed;
    c.degree = std::clamp(degree, 1, 5);
    for (const P2& p : points) {
        c.points.push_back(addPoint(p.x, p.y));
        point(c.points.back())->owner = c.id;
    }
    if (!closed) {
        c.p1 = c.points.front();
        c.p2 = c.points.back();
    }
    m_curves.push_back(c);
    return c.id;
}

Id Sketch::addHandle(Id spline, bool atEnd) {
    const Curve* c = curve(spline);
    if (!c || c->type != CurveType::Spline || !c->fit || !hasEnds(*c)) {
        return 0;
    }
    if (const Id h = atEnd ? c->endHandle : c->startHandle) {
        return h;
    }
    // Along the way the curve leaves the end now, a third of the way to the next point.
    const std::shared_ptr<const BSpline> b = splineOf(*this, *c);
    const double t = atEnd ? b->last() : b->first();
    const P2 end = pointOf(*this, atEnd ? c->p2 : c->p1);
    const P2 next = pointOf(*this, c->points[atEnd ? c->points.size() - 2 : 1]);
    const P2 out = normalized(b->derivative(t)) * (atEnd ? -1.0 : 1.0);
    const P2 at = end + out * (std::max(length(next - end), 1e-6) / 3.0);
    const Id h = addPoint(at.x, at.y);
    point(h)->owner = spline;
    (atEnd ? curve(spline)->endHandle : curve(spline)->startHandle) = h;
    return h;
}

Id Sketch::addEllipse(P2 center, P2 major, double minor, const P2* start, const P2* end) {
    const double a = length(major - center);
    if (!(a > 1e-9) || !(minor > 1e-9) || !std::isfinite(a) || !std::isfinite(minor) || !std::isfinite(center.x) ||
        !std::isfinite(center.y) || (start != nullptr) != (end != nullptr)) {
        return 0;
    }
    const P2 u = (major - center) * (1.0 / a);
    const P2 v{-u.y, u.x};
    // Where the ray from the centre through p meets the ellipse.
    auto onIt = [&](P2 p) {
        const P2 d = p - center;
        const double x = dot(d, u) / a, y = dot(d, v) / minor;
        const double r = std::hypot(x, y);
        const double cs = r > 1e-12 ? x / r : 1.0, sn = r > 1e-12 ? y / r : 0.0;
        return center + u * (a * cs) + v * (minor * sn);
    };
    Curve c;
    c.id = m_next++;
    c.type = CurveType::Ellipse;
    c.number = nextNumber(curveKind(c.type));
    c.center = addPoint(center.x, center.y);
    const P2 b = center + v * minor;
    c.points = {addPoint(major.x, major.y), addPoint(b.x, b.y)};
    if (start) {
        const P2 s = onIt(*start), e = onIt(*end);
        c.p1 = addPoint(s.x, s.y);
        c.p2 = addPoint(e.x, e.y);
    }
    for (Id p : pointsOf(c)) {
        point(p)->owner = c.id;
    }
    m_curves.push_back(c);
    return c.id;
}

Id Sketch::addConic(P2 start, P2 apex, P2 end, double rho) {
    const double span = std::max({length(apex - start), length(end - apex), 1e-300});
    if (!(std::abs(cross(apex - start, end - apex)) > 1e-9 * span * span) || !std::isfinite(rho)) {
        return 0;
    }
    Curve c;
    c.id = m_next++;
    c.type = CurveType::Conic;
    c.number = nextNumber(curveKind(c.type));
    c.p1 = addPoint(start.x, start.y);
    c.points = {addPoint(apex.x, apex.y)};
    c.p2 = addPoint(end.x, end.y);
    c.rho = std::clamp(rho, 0.01, 0.99);
    for (Id p : pointsOf(c)) {
        point(p)->owner = c.id;
    }
    m_curves.push_back(c);
    return c.id;
}

namespace {

bool usable(const TextContour& c) {
    return c.degree >= 1 && c.degree <= 3 && c.poles.size() >= static_cast<size_t>(c.degree) + 1 &&
           (c.poles.size() - 1) % static_cast<size_t>(c.degree) == 0;
}

// Where a glyph of the text stands and which way its baseline runs (unit length), or nothing if the
// text follows a curve that is not there.
std::optional<std::pair<P2, P2>> glyphFrame(const Sketch& s, const Text& t, const Glyph& g) {
    double width = 0.0; // of the glyph's line
    for (const Glyph& other : t.glyphs) {
        if (std::abs(other.y - g.y) < 1e-9) {
            width = std::max(width, other.x + other.advance);
        }
    }
    if (!t.along) {
        const Point* a = s.point(t.anchor);
        if (!a) {
            return std::nullopt;
        }
        const double shift = t.align == TextAlign::Middle ? -0.5 * width : t.align == TextAlign::End ? -width : 0.0;
        const P2 dir{std::cos(t.angle), std::sin(t.angle)};
        return std::pair{P2{a->x, a->y} + dir * (g.x + shift) - perpendicular(dir) * g.y, dir};
    }
    const Curve* k = s.curve(t.along);
    if (!k || (k->type != CurveType::Line && k->type != CurveType::Arc)) {
        return std::nullopt;
    }
    double length = 0.0;
    if (k->type == CurveType::Line) {
        length = sketch::length(pointOf(s, k->p2) - pointOf(s, k->p1));
    } else {
        length = radiusOf(s, *k) * arcSweep(s, *k);
    }
    const double start = t.align == TextAlign::Middle ? 0.5 * (length - width) : t.align == TextAlign::End ? length - width : 0.0;
    const double at = start + g.x + 0.5 * g.advance; // the glyph's middle stands on the curve
    P2 middle, dir;
    if (k->type == CurveType::Line) {
        const P2 a = pointOf(s, t.flip ? k->p2 : k->p1), b = pointOf(s, t.flip ? k->p1 : k->p2);
        dir = normalized(b - a);
        middle = a + dir * at;
    } else {
        const P2 c = centerOf(s, *k);
        const double r = radiusOf(s, *k);
        if (!(r > 1e-12)) {
            return std::nullopt;
        }
        // Round the arc clockwise from its end, the letters outside it (across the top of a
        // circle); flipped, counter-clockwise from its start, inside it (across the bottom).
        const double a0 = arcStart(s, *k), turn = at / r;
        const double angle = t.flip ? a0 + turn : a0 + arcSweep(s, *k) - turn;
        middle = c + P2{std::cos(angle), std::sin(angle)} * r;
        dir = t.flip ? P2{-std::sin(angle), std::cos(angle)} : P2{std::sin(angle), -std::cos(angle)};
    }
    return std::pair{middle - dir * (0.5 * g.advance) - perpendicular(dir) * g.y, dir};
}

} // namespace

Id Sketch::addText(Text spec, P2 at) {
    if (spec.along) {
        const Curve* k = curve(spec.along);
        if (!k || (k->type != CurveType::Line && k->type != CurveType::Arc)) {
            return 0;
        }
    }
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(spec.angle) || !(spec.height > 0.0)) {
        return 0;
    }
    spec.id = m_next++;
    spec.number = nextNumber(kTextKind);
    spec.curves.clear();
    spec.anchor = 0;
    if (!spec.along) {
        spec.anchor = addPoint(at.x, at.y);
        point(spec.anchor)->owner = spec.id;
    }
    m_texts.push_back(std::move(spec));
    Text& t = m_texts.back();
    makeTextCurves(t);
    const Id id = t.id;
    placeText(id);
    return id;
}

Id Sketch::addPattern(Pattern spec) {
    std::vector<Id> seeds;
    for (Id id : spec.seeds) {
        if (copyable(*this, id) && std::find(seeds.begin(), seeds.end(), id) == seeds.end()) {
            seeds.push_back(id);
        }
    }
    spec.seeds = std::move(seeds);
    if (spec.seeds.empty()) {
        return 0;
    }
    if (spec.kind == PatternKind::Linear) {
        for (Id along : {spec.along, spec.along2}) {
            const Curve* k = along ? curve(along) : nullptr;
            if (along && (!k || k->type != CurveType::Line || k->text)) {
                return 0;
            }
        }
        if (!std::isfinite(spec.angle) || !std::isfinite(spec.angle2) || !std::isfinite(spec.spacing) ||
            !std::isfinite(spec.spacing2) || !countsFit(spec)) {
            return 0;
        }
        spec.center = 0;
    } else {
        const Point* c = point(spec.center);
        if (!c || isLetterPoint(*c) || !std::isfinite(spec.sweep) || spec.sweep == 0.0 || !countsFit(spec)) {
            return 0;
        }
        spec.along = spec.along2 = 0;
        spec.count2 = 1;
    }
    if (spec.count * patternRows(spec) < 2) {
        return 0; // nothing to copy: only a count changed later may come to that
    }
    spec.id = m_next++;
    spec.number = nextNumber(spec.kind == PatternKind::Linear ? kLinearPatternKind : kCircularPatternKind);
    spec.copies.clear();
    const Id id = spec.id;
    m_patterns.push_back(std::move(spec));
    updatePattern(id);
    return id;
}

void Sketch::updatePatterns() {
    std::vector<Id> ids;
    for (const Pattern& p : m_patterns) {
        ids.push_back(p.id);
    }
    for (Id id : ids) {
        updatePattern(id);
    }
}

void Sketch::updatePattern(Id id) {
    Pattern* p = pattern(id);
    if (!p) {
        return;
    }
    std::vector<Id> unwanted;
    // Seeds that went, or can no longer be copied, leave with their copies.
    for (size_t n = p->seeds.size(); n-- > 0;) {
        if (!copyable(*this, p->seeds[n])) {
            p->seeds.erase(p->seeds.begin() + static_cast<std::ptrdiff_t>(n));
            for (PatternCopy& c : p->copies) {
                if (n < c.items.size()) {
                    unwanted.push_back(c.items[n]);
                    c.items.erase(c.items.begin() + static_cast<std::ptrdiff_t>(n));
                }
            }
        }
    }
    // Instances outside the counts, or skipped, go; so do copies that no longer match their seed.
    const int rows = patternRows(*p);
    auto wanted = [&](int i, int j) {
        return i >= 0 && j >= 0 && i < p->count && j < rows && (i || j) &&
               std::find(p->skip.begin(), p->skip.end(), std::pair{i, j}) == p->skip.end();
    };
    std::erase_if(p->copies, [&](const PatternCopy& c) {
        if (wanted(c.i, c.j)) {
            return false;
        }
        unwanted.insert(unwanted.end(), c.items.begin(), c.items.end());
        return true;
    });
    for (PatternCopy& c : p->copies) {
        c.items.resize(p->seeds.size(), 0);
        for (size_t n = 0; n < c.items.size(); ++n) {
            Id& item = c.items[n];
            if (item && !sameShape(*this, p->seeds[n], item)) {
                unwanted.push_back(item);
                item = 0;
            } else if (Curve* k = item ? curve(item) : nullptr) {
                const Curve* seed = curve(p->seeds[n]);
                k->rho = seed->rho;
                k->construction = seed->construction;
            } else if (Point* q = item ? point(item) : nullptr) {
                q->construction = point(p->seeds[n])->construction;
            }
        }
    }
    for (Id gone : unwanted) {
        if (gone && (curve(gone) || point(gone))) {
            remove(gone); // no longer a copy in any pattern: removed as itself
        }
    }
    // Removing may have changed the lists.
    p = pattern(id);
    if (!p) {
        return;
    }
    for (int j = 0; j < patternRows(*p); ++j) {
        for (int i = 0; i < p->count; ++i) {
            if (!wanted(i, j)) {
                continue;
            }
            auto at = std::find_if(p->copies.begin(), p->copies.end(), [&](const PatternCopy& c) { return c.i == i && c.j == j; });
            if (at == p->copies.end()) {
                p->copies.push_back({i, j, std::vector<Id>(p->seeds.size(), 0)});
                at = p->copies.end() - 1;
            }
            for (size_t n = 0; n < p->seeds.size(); ++n) {
                if (!at->items[n]) {
                    at->items[n] = copyItem(p->seeds[n], *p, i, j);
                }
            }
        }
    }
    std::sort(p->copies.begin(), p->copies.end(),
              [](const PatternCopy& a, const PatternCopy& b) { return std::pair{a.j, a.i} < std::pair{b.j, b.i}; });
    // Every copy where the pattern puts it now, so a solve starts from copies that agree with their
    // seeds and moves the seeds only for what is asked of them (a new spacing moves copies alone).
    for (const PatternCopy& c : p->copies) {
        for (size_t n = 0; n < c.items.size(); ++n) {
            const Curve* seed = curve(p->seeds[n]);
            Curve* copy = curve(c.items[n]);
            std::vector<std::pair<Id, Id>> pairs;
            if (seed && copy) {
                const std::vector<Id> from = pointsOf(*seed), to = pointsOf(*copy);
                for (size_t k = 0; k < from.size() && k < to.size(); ++k) {
                    pairs.push_back({from[k], to[k]});
                }
                copy->radius = seed->radius;
            } else if (!seed && !copy) {
                pairs.push_back({p->seeds[n], c.items[n]});
            }
            for (const auto& [from, to] : pairs) {
                const Point* a = point(from);
                if (Point* b = point(to); a && b) {
                    const P2 q = patternPlace(*p, c.i, c.j, {a->x, a->y});
                    b->x = q.x;
                    b->y = q.y;
                }
            }
        }
    }
}

P2 Sketch::patternPlace(const Pattern& p, int i, int j, P2 at) const {
    if (p.kind == PatternKind::Linear) {
        return at + patternDirection(*this, p.along, p.angle) * (i * p.spacing) +
               patternDirection(*this, p.along2, p.angle2) * (j * p.spacing2);
    }
    const Point* c = point(p.center);
    const P2 o = c ? P2{c->x, c->y} : P2{};
    const double t = i * patternStep(p), ct = std::cos(t), st = std::sin(t);
    const P2 r = at - o;
    return o + P2{ct * r.x - st * r.y, st * r.x + ct * r.y};
}

const Pattern* Sketch::copyOf(Id id, int* i, int* j) const {
    Id item = id;
    if (const Point* q = point(id); q && q->owner && curve(q->owner)) {
        item = q->owner;
    }
    for (const Pattern& p : m_patterns) {
        for (const PatternCopy& c : p.copies) {
            if (std::find(c.items.begin(), c.items.end(), item) != c.items.end()) {
                if (i) {
                    *i = c.i;
                }
                if (j) {
                    *j = c.j;
                }
                return &p;
            }
        }
    }
    return nullptr;
}

Id Sketch::copyItem(Id seed, const Pattern& p, int i, int j) {
    auto place = [&](Id id) {
        const Point* q = point(id);
        return patternPlace(p, i, j, {q->x, q->y});
    };
    if (const Point* q = point(seed); q && !q->owner) {
        const P2 at = place(seed);
        const bool construction = q->construction;
        const Id n = addPoint(at.x, at.y);
        point(n)->construction = construction;
        return n;
    }
    const Curve* found = curve(seed);
    if (!found) {
        return 0;
    }
    Curve c = *found;
    std::vector<std::pair<Id, P2>> moved;
    for (Id q : pointsOf(c)) {
        moved.push_back({q, place(q)});
    }
    c.id = m_next++;
    c.number = nextNumber(curveKind(c.type));
    std::map<Id, Id> map{{0, 0}};
    for (const auto& [old, at] : moved) {
        const bool construction = point(old)->construction;
        const Id n = addPoint(at.x, at.y);
        point(n)->owner = c.id;
        point(n)->construction = construction;
        map[old] = n;
    }
    c.center = map[c.center];
    c.p1 = map[c.p1];
    c.p2 = map[c.p2];
    for (Id& q : c.points) {
        q = map[q];
    }
    c.startHandle = map[c.startHandle];
    c.endHandle = map[c.endHandle];
    m_curves.push_back(c);
    return c.id;
}

void Sketch::makeTextCurves(Text& t) {
    for (const Glyph& g : t.glyphs) {
        for (const TextContour& contour : g.contours) {
            if (!usable(contour)) {
                continue;
            }
            Curve c;
            c.id = m_next++;
            c.type = CurveType::Spline;
            c.degree = contour.degree;
            c.text = t.id;
            c.closed = true; // a clamped loop (Spline.h): its last point is on its first
            c.construction = t.construction;
            for (size_t i = 0; i < contour.poles.size(); ++i) {
                Point p;
                p.id = m_next++;
                p.owner = c.id;
                p.fixed = true;
                m_points.push_back(p);
                c.points.push_back(p.id);
            }
            // Clamped, its Bezier pieces meeting at knots as many as the degree.
            const int pieces = static_cast<int>(contour.poles.size() - 1) / contour.degree;
            c.knots.assign(static_cast<size_t>(contour.degree) + 1, 0.0);
            for (int i = 1; i < pieces; ++i) {
                c.knots.insert(c.knots.end(), static_cast<size_t>(contour.degree), static_cast<double>(i));
            }
            c.knots.insert(c.knots.end(), static_cast<size_t>(contour.degree) + 1, static_cast<double>(pieces));
            m_curves.push_back(c);
            t.curves.push_back(c.id);
        }
    }
}

void Sketch::setGlyphs(Id id, std::vector<Glyph> glyphs) {
    Text* t = text(id);
    if (!t) {
        return;
    }
    std::vector<Id> gone;
    for (Id c : t->curves) {
        gone.push_back(c);
        if (const Curve* k = curve(c)) {
            for (Id p : pointsOf(*k)) {
                gone.push_back(p);
            }
        }
    }
    auto isGone = [&gone](Id x) { return std::find(gone.begin(), gone.end(), x) != gone.end(); };
    std::erase_if(m_points, [&](const Point& p) { return isGone(p.id); });
    std::erase_if(m_curves, [&](const Curve& c) { return isGone(c.id); });
    std::erase_if(m_constraints, [&](const Constraint& c) { return std::any_of(c.refs.begin(), c.refs.end(), isGone); });
    t = text(id);
    t->curves.clear();
    t->glyphs = std::move(glyphs);
    makeTextCurves(*t);
    placeText(id);
}

void Sketch::placeText(Id id) {
    const Text* t = text(id);
    if (!t) {
        return;
    }
    size_t next = 0;
    for (const Glyph& g : t->glyphs) {
        const std::optional<std::pair<P2, P2>> frame = glyphFrame(*this, *t, g);
        for (const TextContour& contour : g.contours) {
            if (!usable(contour)) {
                continue;
            }
            const Curve* c = next < t->curves.size() ? curve(t->curves[next]) : nullptr;
            ++next;
            if (!c || !frame || c->points.size() != contour.poles.size()) {
                continue;
            }
            const auto [origin, dir] = *frame;
            const P2 up = perpendicular(dir);
            for (size_t i = 0; i < contour.poles.size(); ++i) {
                const P2 q = origin + dir * contour.poles[i].x + up * contour.poles[i].y;
                Point* p = point(c->points[i]);
                p->x = q.x;
                p->y = q.y;
            }
        }
    }
}

void Sketch::placeTexts() {
    for (const Text& t : m_texts) {
        placeText(t.id);
    }
}

Id Sketch::addConstraint(Constraint c) {
    c.id = m_next++;
    c.number = nextNumber(isDimension(c.type) ? kDimensionKind : static_cast<int>(c.type));
    m_constraints.push_back(std::move(c));
    return m_constraints.back().id;
}

void Sketch::followDimensions() {
    std::map<Id, Id> instead; // of a dimension that is gone, the first of those that went with it
    for (Constraint& c : m_constraints) {
        if (!c.with) {
            continue;
        }
        const Constraint* lead = constraint(c.with);
        if (!lead) {
            const auto [it, first] = instead.try_emplace(c.with, c.id);
            c.with = first ? 0 : it->second;
            lead = first ? nullptr : constraint(c.with);
        }
        if (lead) {
            c.value = lead->value;
            c.driving = lead->driving;
        }
    }
}

Id Sketch::addRelation(ConstraintType type, std::vector<Id> refs) {
    Constraint c;
    c.type = type;
    c.refs = std::move(refs);
    for (size_t i = 0; i < c.refs.size(); ++i) {
        if (std::find(c.refs.begin() + static_cast<std::ptrdiff_t>(i) + 1, c.refs.end(), c.refs[i]) != c.refs.end()) {
            return 0; // nothing is related to itself
        }
    }
    if (type == ConstraintType::Fix) {
        if (c.refs.size() != 1) {
            return 0;
        }
        if (const Point* p = point(c.refs[0])) {
            c.anchor = {p->x, p->y};
        } else if (const Curve* k = curve(c.refs[0])) {
            for (Id pid : pointsOf(*k)) {
                if (const Point* q = point(pid)) {
                    c.anchor.push_back(q->x);
                    c.anchor.push_back(q->y);
                }
            }
            if (k->type == CurveType::Circle) {
                c.anchor.push_back(k->radius);
            }
        } else {
            return 0;
        }
    } else if (type == ConstraintType::Curvature && c.refs.size() == 2) {
        // Where the nearest ends of the two meet, joined if they are not yet; a fit spline's end
        // there gets a handle, as for Tangent.
        const Curve* a = curve(c.refs[0]);
        const Curve* b = curve(c.refs[1]);
        if (!a || !b || a == b || !hasEnds(*a) || !hasEnds(*b) || !(isFreeform(*a) || isFreeform(*b))) {
            return 0;
        }
        Id ea = 0, eb = 0;
        double best = 1e300;
        for (Id x : {a->p1, a->p2}) {
            for (Id y : {b->p1, b->p2}) {
                const double d = std::hypot(point(x)->x - point(y)->x, point(x)->y - point(y)->y);
                if (d < best) {
                    best = d;
                    ea = x;
                    eb = y;
                }
            }
        }
        const bool joined = std::any_of(m_constraints.begin(), m_constraints.end(), [&](const Constraint& k) {
            return k.type == ConstraintType::Coincident && k.refs.size() == 2 &&
                   ((k.refs[0] == ea && k.refs[1] == eb) || (k.refs[0] == eb && k.refs[1] == ea));
        });
        const Id aid = a->id, bid = b->id;
        const bool aFit = a->type == CurveType::Spline && a->fit, bFit = b->type == CurveType::Spline && b->fit;
        const bool aEnd = ea == a->p2, bEnd = eb == b->p2;
        if (!joined && !addRelation(ConstraintType::Coincident, {ea, eb})) {
            return 0;
        }
        if (aFit) {
            addHandle(aid, aEnd);
        }
        if (bFit) {
            addHandle(bid, bEnd);
        }
    } else if (type == ConstraintType::Tangent && c.refs.size() == 2) {
        const Curve* a = curve(c.refs[0]);
        const Curve* b = curve(c.refs[1]);
        if (!a || !b || (a->type == CurveType::Line && b->type == CurveType::Line)) {
            return 0;
        }
        if (isFreeform(*a) || isFreeform(*b)) {
            // Tangent where an end of the spline (or conic) meets the other curve, or where an
            // ellipse touches it. A fit spline's end takes its direction from a handle, which it
            // gets now if it has none.
            for (const Curve* k : {a, b}) {
                const Curve* other = k == a ? b : a;
                if (k->type != CurveType::Spline) {
                    continue;
                }
                if (!hasEnds(*k)) {
                    return 0;
                }
                if (k->fit) {
                    const bool atEnd = distanceToCurve(*this, *other, pointOf(*this, k->p2)) <
                                       distanceToCurve(*this, *other, pointOf(*this, k->p1));
                    addHandle(k->id, atEnd);
                }
            }
            if (b->type == CurveType::Line) {
                std::swap(c.refs[0], c.refs[1]); // keep a line first
            }
        } else if (a->type != CurveType::Line && b->type != CurveType::Line) {
            const Point* ca = point(a->center);
            const Point* cb = point(b->center);
            const double ra = a->type == CurveType::Circle ? a->radius : arcRadius(*a);
            const double rb = b->type == CurveType::Circle ? b->radius : arcRadius(*b);
            const double d = std::hypot(cb->x - ca->x, cb->y - ca->y);
            c.variant = std::abs(d - (ra + rb)) <= std::abs(d - std::abs(ra - rb)) ? 0 : 1;
        } else if (b->type == CurveType::Line) {
            std::swap(c.refs[0], c.refs[1]); // keep the line first
        }
    }
    return addConstraint(std::move(c));
}

Id Sketch::addDimension(ConstraintType type, std::vector<Id> refs, std::optional<double> value) {
    Constraint c;
    c.type = type;
    c.refs = std::move(refs);
    const std::optional<double> measured = measure(c);
    if (!value && !measured) {
        return 0;
    }
    c.value = value.value_or(*measured);
    return addConstraint(std::move(c));
}

void Sketch::renumber(Id id) {
    if (Curve* c = curve(id)) {
        c->number = nextNumber(curveKind(c->type));
    }
}

bool Sketch::remove(Id id) {
    if (id == m_origin) {
        return false;
    }
    // A text goes whole: its curves, their points and its anchor.
    if (const Curve* c = curve(id); c && c->text) {
        return remove(c->text);
    }
    if (const Point* p = point(id); p && p->owner) {
        if (text(p->owner)) {
            return remove(p->owner);
        }
        if (const Curve* c = curve(p->owner); c && c->text) {
            return remove(c->text);
        }
    }
    // A pattern's copy takes its whole instance, which the pattern skips from then on.
    {
        int i = 0, j = 0;
        if (const Pattern* p = copyOf(id, &i, &j)) {
            const Id pid = p->id;
            pattern(pid)->skip.push_back({i, j});
            updatePattern(pid);
            return true;
        }
    }
    std::vector<Id> gone{id};
    if (pattern(id)) {
        // Its copies go below.
    } else if (const Text* t = text(id)) {
        for (Id c : t->curves) {
            gone.push_back(c);
            if (const Curve* k = curve(c)) {
                for (Id p : pointsOf(*k)) {
                    gone.push_back(p);
                }
            }
        }
        if (t->anchor) {
            gone.push_back(t->anchor);
        }
    } else if (const Curve* c = curve(id)) {
        for (Id p : pointsOf(*c)) {
            gone.push_back(p);
        }
    } else if (const Point* p = point(id); p && p->owner) {
        Curve* k = curve(p->owner);
        if (k && k->type == CurveType::Spline) {
            // A spline loses a handle, or one of its points while it keeps enough of them.
            if (id == k->startHandle || id == k->endHandle) {
                (id == k->startHandle ? k->startHandle : k->endHandle) = 0;
            } else if (k->points.size() > (k->closed ? 3u : 2u)) {
                std::erase(k->points, id);
                if (!k->closed) {
                    k->p1 = k->points.front();
                    k->p2 = k->points.back();
                }
                if (k->points.size() < 3) {
                    // Too few points to bend: handles would be all the curve had left to go on.
                    for (Id h : {k->startHandle, k->endHandle}) {
                        if (h) {
                            gone.push_back(h);
                        }
                    }
                    k->startHandle = k->endHandle = 0;
                }
            } else {
                return remove(p->owner);
            }
        } else {
            return remove(p->owner); // a curve's own point goes with its curve
        }
    } else if (!p && !constraint(id)) {
        return false;
    }
    auto isGone = [&gone](Id x) { return std::find(gone.begin(), gone.end(), x) != gone.end(); };
    // Patterns: one that goes takes its copies, a seed that goes its copies, the last seed the pattern
    // (and a copy may be another pattern's seed).
    for (bool more = true; more;) {
        more = false;
        for (const Pattern& p : m_patterns) {
            const bool whole = isGone(p.id) || std::all_of(p.seeds.begin(), p.seeds.end(), isGone);
            if (whole && !isGone(p.id)) {
                gone.push_back(p.id);
                more = true;
            }
            for (const PatternCopy& c : p.copies) {
                for (size_t n = 0; n < c.items.size() && n < p.seeds.size(); ++n) {
                    const Id item = c.items[n];
                    if ((whole || isGone(p.seeds[n])) && item && !isGone(item)) {
                        gone.push_back(item);
                        if (const Curve* k = curve(item)) {
                            for (Id q : pointsOf(*k)) {
                                gone.push_back(q);
                            }
                        }
                        more = true;
                    }
                }
            }
        }
    }
    // A pattern whose line goes keeps its direction; one whose centre goes gets a point there.
    std::vector<std::pair<Id, P2>> lostCentres;
    for (Pattern& p : m_patterns) {
        if (isGone(p.id)) {
            continue;
        }
        for (auto [along, angle] : {std::pair{&p.along, &p.angle}, std::pair{&p.along2, &p.angle2}}) {
            if (*along && isGone(*along)) {
                const P2 d = patternDirection(*this, *along, *angle);
                *angle = std::atan2(d.y, d.x);
                *along = 0;
            }
        }
        if (p.center && isGone(p.center)) {
            const Point* c = point(p.center);
            lostCentres.push_back({p.id, c ? P2{c->x, c->y} : P2{}});
        }
    }
    // A text that followed a curve that goes stays where it began, straight on from there.
    std::vector<std::pair<Id, std::pair<P2, P2>>> unfollowed;
    for (const Text& t : m_texts) {
        if (t.along && isGone(t.along) && !isGone(t.id)) {
            Glyph first;
            first.advance = t.glyphs.empty() ? 0.0 : t.glyphs.front().advance;
            first.x = t.glyphs.empty() ? 0.0 : t.glyphs.front().x;
            if (const auto frame = glyphFrame(*this, t, first)) {
                unfollowed.push_back({t.id, {frame->first - frame->second * first.x, frame->second}});
            } else {
                unfollowed.push_back({t.id, {P2{}, P2{1.0, 0.0}}});
            }
        }
    }
    std::erase_if(m_points, [&](const Point& p) { return isGone(p.id); });
    std::erase_if(m_curves, [&](const Curve& c) { return isGone(c.id); });
    std::erase_if(m_texts, [&](const Text& t) { return isGone(t.id); });
    std::erase_if(m_patterns, [&](const Pattern& p) { return isGone(p.id); });
    for (Pattern& p : m_patterns) {
        for (size_t n = p.seeds.size(); n-- > 0;) {
            if (isGone(p.seeds[n])) {
                p.seeds.erase(p.seeds.begin() + static_cast<std::ptrdiff_t>(n));
                for (PatternCopy& c : p.copies) {
                    if (n < c.items.size()) {
                        c.items.erase(c.items.begin() + static_cast<std::ptrdiff_t>(n));
                    }
                }
            }
        }
        for (PatternCopy& c : p.copies) {
            for (Id& item : c.items) {
                if (isGone(item)) {
                    item = 0; // made again before the next solve
                }
            }
        }
    }
    for (const auto& [pid, at] : lostCentres) {
        const Id c = addPoint(at.x, at.y);
        pattern(pid)->center = c;
    }
    std::erase_if(m_constraints, [&](const Constraint& c) {
        return isGone(c.id) || std::any_of(c.refs.begin(), c.refs.end(), isGone);
    });
    for (const auto& [tid, frame] : unfollowed) {
        const Id anchor = addPoint(frame.first.x, frame.first.y);
        Text* t = text(tid);
        point(anchor)->owner = tid;
        t->anchor = anchor;
        t->along = 0;
        t->flip = false;
        t->angle = std::atan2(frame.second.y, frame.second.x);
        t->align = TextAlign::Start;
        placeText(tid);
    }
    return true;
}

namespace {
// Each list is in id order (ids are handed out increasing, removal keeps the order, and loading
// sorts), so a lookup is a binary search: geometry code looks points up in its inner loops.
template <typename T>
T* byId(std::vector<T>& items, Id id) {
    const auto it = std::lower_bound(items.begin(), items.end(), id, [](const T& item, Id key) { return item.id < key; });
    return it != items.end() && it->id == id ? &*it : nullptr;
}
} // namespace

Point* Sketch::point(Id id) { return byId(m_points, id); }
Pattern* Sketch::pattern(Id id) { return byId(m_patterns, id); }
const Pattern* Sketch::pattern(Id id) const { return const_cast<Sketch*>(this)->pattern(id); }
Text* Sketch::text(Id id) { return byId(m_texts, id); }
const Text* Sketch::text(Id id) const { return const_cast<Sketch*>(this)->text(id); }
const Point* Sketch::point(Id id) const { return const_cast<Sketch*>(this)->point(id); }

Curve* Sketch::curve(Id id) { return byId(m_curves, id); }
const Curve* Sketch::curve(Id id) const { return const_cast<Sketch*>(this)->curve(id); }

Constraint* Sketch::constraint(Id id) { return byId(m_constraints, id); }
const Constraint* Sketch::constraint(Id id) const { return const_cast<Sketch*>(this)->constraint(id); }

double Sketch::arcRadius(const Curve& arc) const {
    const Point* c = point(arc.center);
    const Point* s = point(arc.p1);
    return c && s ? std::hypot(s->x - c->x, s->y - c->y) : 0.0;
}

std::optional<double> Sketch::measure(const Constraint& c) const {
    auto pt = [this](Id id) { return point(id); };
    auto len = [this](const Curve* l) {
        const Point* a = point(l->p1);
        const Point* b = point(l->p2);
        return std::hypot(b->x - a->x, b->y - a->y);
    };
    const std::vector<Id>& r = c.refs;
    switch (c.type) {
    case ConstraintType::Distance:
        if (r.size() == 1) {
            if (const Curve* l = curve(r[0]); l && l->type == CurveType::Line) {
                return len(l);
            }
        } else if (r.size() == 2) {
            const Point* a = pt(r[0]);
            const Point* b = pt(r[1]);
            if (a && b) {
                return std::hypot(b->x - a->x, b->y - a->y);
            }
            const Curve* l = curve(r[1]);
            if (const Curve* k = curve(r[0]); k && l && isRound(*k) && isRound(*l)) {
                return std::abs((l->type == CurveType::Circle ? l->radius : arcRadius(*l)) -
                                (k->type == CurveType::Circle ? k->radius : arcRadius(*k)));
            }
            if (!a && curve(r[0]) && curve(r[0])->type == CurveType::Line) {
                a = pt(curve(r[0])->p1); // parallel lines: from a point of the first
            }
            if (a && l && l->type == CurveType::Line) {
                const Point* p1 = pt(l->p1);
                const Point* p2 = pt(l->p2);
                const double dx = p2->x - p1->x, dy = p2->y - p1->y;
                const double n = std::hypot(dx, dy);
                return n > 0 ? std::abs(dx * (a->y - p1->y) - dy * (a->x - p1->x)) / n : 0.0;
            }
        }
        return std::nullopt;
    case ConstraintType::HorizontalDistance:
    case ConstraintType::VerticalDistance:
        if (r.size() == 2 && pt(r[0]) && pt(r[1])) {
            return c.type == ConstraintType::HorizontalDistance ? std::abs(pt(r[1])->x - pt(r[0])->x)
                                                                : std::abs(pt(r[1])->y - pt(r[0])->y);
        }
        return std::nullopt;
    case ConstraintType::Angle:
        if (r.size() == 2 && curve(r[0]) && curve(r[1]) && curve(r[0])->type == CurveType::Line &&
            curve(r[1])->type == CurveType::Line) {
            const Curve* a = curve(r[0]);
            const Curve* b = curve(r[1]);
            const double ax = pt(a->p2)->x - pt(a->p1)->x, ay = pt(a->p2)->y - pt(a->p1)->y;
            const double bx = pt(b->p2)->x - pt(b->p1)->x, by = pt(b->p2)->y - pt(b->p1)->y;
            const double angle = std::abs(std::atan2(ax * by - ay * bx, ax * bx + ay * by));
            return c.variant == 1 ? std::numbers::pi - angle : angle;
        }
        return std::nullopt;
    case ConstraintType::Radius:
    case ConstraintType::Diameter:
        if (r.size() == 1 && curve(r[0])) {
            const Curve* k = curve(r[0]);
            if (!isRound(*k)) {
                return std::nullopt;
            }
            const double radius = k->type == CurveType::Circle ? k->radius : arcRadius(*k);
            return c.type == ConstraintType::Radius ? radius : 2.0 * radius;
        }
        return std::nullopt;
    default: return std::nullopt;
    }
}

std::string Sketch::name(Id id) const {
    if (const Pattern* p = pattern(id)) {
        return (p->kind == PatternKind::Linear ? "LinearPattern" : "CircularPattern") + std::to_string(p->number);
    }
    if (const Text* t = text(id)) {
        return "Text" + std::to_string(t->number);
    }
    if (const Curve* c = curve(id); c && c->text) { // "Text2.3": its third outline
        if (const Text* t = text(c->text)) {
            const auto at = std::find(t->curves.begin(), t->curves.end(), id);
            return "Text" + std::to_string(t->number) + "." + std::to_string(at - t->curves.begin() + 1);
        }
    }
    if (const Curve* c = curve(id)) {
        switch (c->type) {
        case CurveType::Line: return "Line" + std::to_string(c->number);
        case CurveType::Circle: return "Circle" + std::to_string(c->number);
        case CurveType::Arc: return "Arc" + std::to_string(c->number);
        case CurveType::Spline: return "Spline" + std::to_string(c->number);
        case CurveType::Ellipse: return "Ellipse" + std::to_string(c->number);
        case CurveType::Conic: return "Conic" + std::to_string(c->number);
        }
    }
    if (id == m_origin) {
        return "Origin";
    }
    if (const Point* p = point(id)) {
        return "Point" + std::to_string(p->number);
    }
    if (const Constraint* c = constraint(id)) {
        if (const Constraint* lead = c->with ? constraint(c->with) : nullptr) {
            c = lead; // the one there is to see
        }
        return (isDimension(c->type) ? std::string("D") : std::string(typeName(c->type))) + std::to_string(c->number);
    }
    return "Item" + std::to_string(id);
}

} // namespace bl::sketch
