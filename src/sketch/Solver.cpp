#include "sketch/Solver.h"

#include "sketch/Geometry.h"
#include "sketch/Spline.h"

#include <Eigen/Dense>
#include <Eigen/Sparse>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <unordered_map>

namespace bl::sketch {

const char* statusName(SketchStatus status) {
    switch (status) {
    case SketchStatus::UnderDefined: return "Under Defined";
    case SketchStatus::FullyDefined: return "Fully Defined";
    case SketchStatus::OverDefined: return "Over Defined";
    }
    return "";
}

bool SolveResult::isDefined(Id id) const { return std::find(defined.begin(), defined.end(), id) != defined.end(); }

namespace {

using Vec = std::vector<double>;
using Fn = std::function<double(const Vec&)>;

struct Equation {
    Id constraint = 0;      // 0: internal (an arc keeps its end point on its circle)
    std::vector<int> slots; // values it reads
    Fn f;
};

// Signed distance of point p from the line through a and b (slots of x coordinates).
double lineDistance(const Vec& x, int a, int b, int p) {
    const double dx = x[b] - x[a], dy = x[b + 1] - x[a + 1];
    const double n = std::hypot(dx, dy);
    return n > 1e-300 ? (dx * (x[p + 1] - x[a + 1]) - dy * (x[p] - x[a])) / n : std::hypot(x[p] - x[a], x[p + 1] - x[a + 1]);
}

// How far point p lies off the ellipse round ce whose half axes end at ma (major) and mi (minor),
// measured along the ray from the centre and scaled to about millimetres near the curve: zero on
// it, negative inside.
double ellipseOffset(const Vec& x, int ce, int ma, int mi, int p) {
    const double ux = x[ma] - x[ce], uy = x[ma + 1] - x[ce + 1];
    const double a = std::hypot(ux, uy), b = std::hypot(x[mi] - x[ce], x[mi + 1] - x[ce + 1]);
    const double dx = x[p] - x[ce], dy = x[p + 1] - x[ce + 1];
    if (a < 1e-300 || b < 1e-300) {
        return std::hypot(dx, dy);
    }
    const double along = (dx * ux + dy * uy) / (a * a), across = (dy * ux - dx * uy) / (a * b);
    return (std::hypot(along, across) - 1.0) * std::sqrt(a * b);
}

// The counter-clockwise tangent of that ellipse at its point p (not normalised).
P2 ellipseTangent(const Vec& x, int ce, int ma, int mi, int p) {
    const double ux = x[ma] - x[ce], uy = x[ma + 1] - x[ce + 1];
    const double a = std::max(1e-300, std::hypot(ux, uy)), b = std::hypot(x[mi] - x[ce], x[mi + 1] - x[ce + 1]);
    const P2 u{ux / a, uy / a}, w{-u.y, u.x};
    const double dx = x[p] - x[ce], dy = x[p + 1] - x[ce + 1];
    const double cs = (dx * u.x + dy * u.y) / a, sn = (dx * w.x + dy * w.y) / std::max(1e-300, b);
    return u * (-a * sn) + w * (b * cs);
}

// The equations of one sketch, over a flat value vector x (point x, y pairs and circle radii).
class System {
public:
    System(const Sketch& sketch, Id skip) : m_sketch(sketch), m_skip(skip) {
        for (const Point& p : sketch.points()) {
            m_pointSlot[p.id] = static_cast<int>(x.size());
            x.push_back(p.x);
            x.push_back(p.y);
            column.push_back(p.fixed ? -1 : 0);
            column.push_back(p.fixed ? -1 : 0);
        }
        for (const Curve& c : sketch.curves()) {
            if (c.type == CurveType::Circle) {
                m_radiusSlot[c.id] = static_cast<int>(x.size());
                x.push_back(c.radius);
                column.push_back(0);
            }
        }
        for (int& c : column) {
            if (c == 0) {
                c = static_cast<int>(slotOf.size());
                slotOf.push_back(static_cast<int>(&c - column.data()));
            }
        }
        // Arcs keep both end points on one circle. Ellipses keep their half axes at right angles, and
        // a partial one its ends on it.
        for (const Curve& c : sketch.curves()) {
            if (c.type == CurveType::Arc) {
                const int ce = P(c.center), s = P(c.p1), e = P(c.p2);
                add(0, {ce, ce + 1, s, s + 1, e, e + 1}, [ce, s, e](const Vec& v) {
                    return std::hypot(v[e] - v[ce], v[e + 1] - v[ce + 1]) - std::hypot(v[s] - v[ce], v[s + 1] - v[ce + 1]);
                });
            } else if (c.type == CurveType::Ellipse && c.points.size() == 2) {
                const int ce = P(c.center), ma = P(c.points[0]), mi = P(c.points[1]);
                add(0, {ce, ce + 1, ma, ma + 1, mi, mi + 1}, [ce, ma, mi](const Vec& v) {
                    const double ux = v[ma] - v[ce], uy = v[ma + 1] - v[ce + 1];
                    return (ux * (v[mi] - v[ce]) + uy * (v[mi + 1] - v[ce + 1])) / std::max(1e-300, std::hypot(ux, uy));
                });
                for (Id end : {c.p1, c.p2}) {
                    if (end) {
                        const int q = P(end);
                        add(0, {ce, ce + 1, ma, ma + 1, mi, mi + 1, q, q + 1},
                            [ce, ma, mi, q](const Vec& v) { return ellipseOffset(v, ce, ma, mi, q); });
                    }
                }
            }
        }
        for (const Pattern& p : sketch.patterns()) {
            holdCopies(p);
        }
        for (const Constraint& c : sketch.constraints()) {
            if (c.id != skip && (c.driving || !isDimension(c.type))) {
                build(c);
            }
        }
        takeSides();
    }

    // Angles between lines are kept on the side they are on now (see Side).
    void takeSides() {
        for (const std::shared_ptr<Side>& s : m_sides) {
            const double ux = x[s->b] - x[s->a], uy = x[s->b + 1] - x[s->a + 1];
            const double wx = x[s->q] - x[s->p], wy = x[s->q + 1] - x[s->p + 1];
            s->sign = ux * wy - uy * wx < 0.0 ? -1.0 : 1.0;
        }
    }

    int variables() const { return static_cast<int>(slotOf.size()); }

    // Whether `c` adds an equation: a relation over the wrong number or kinds of entities adds none.
    bool adds(const Constraint& c) {
        const size_t before = eqs.size();
        build(c);
        return eqs.size() > before;
    }

    Eigen::VectorXd residuals(const Vec& v) const {
        Eigen::VectorXd f(static_cast<Eigen::Index>(eqs.size()));
        for (size_t i = 0; i < eqs.size(); ++i) {
            f[static_cast<Eigen::Index>(i)] = eqs[i].f(v);
        }
        return f;
    }

    // Central differences, one equation at a time over the few values it reads.
    Eigen::SparseMatrix<double> jacobian(Vec& v) const {
        std::vector<Eigen::Triplet<double>> t;
        t.reserve(eqs.size() * 4);
        for (size_t i = 0; i < eqs.size(); ++i) {
            for (int s : eqs[i].slots) {
                if (column[s] < 0) {
                    continue;
                }
                const double keep = v[s];
                const double h = 1e-7 * std::max(1.0, std::abs(keep));
                v[s] = keep + h;
                const double fp = eqs[i].f(v);
                v[s] = keep - h;
                const double fm = eqs[i].f(v);
                v[s] = keep;
                const double d = (fp - fm) / (2.0 * h);
                if (d != 0.0) {
                    t.emplace_back(static_cast<int>(i), column[s], d);
                }
            }
        }
        Eigen::SparseMatrix<double> j(static_cast<Eigen::Index>(eqs.size()), variables());
        j.setFromTriplets(t.begin(), t.end());
        return j;
    }

    void writeBack(Sketch& sketch) const {
        for (Point& p : sketch.points()) {
            const int s = m_pointSlot.at(p.id);
            p.x = x[s];
            p.y = x[s + 1];
        }
        for (Curve& c : sketch.curves()) {
            if (c.type == CurveType::Circle) {
                c.radius = x[m_radiusSlot.at(c.id)];
            }
        }
    }

    // A curve of `sketch` that had a size and has none left where the points and radii are now, or 0.
    Id collapsed(const Sketch& sketch) const {
        constexpr double kGone = 1e-7, kSome = 1e-5; // mm
        const auto now = [this](Id id) { return P2{x[m_pointSlot.at(id)], x[m_pointSlot.at(id) + 1]}; };
        for (const Curve& c : sketch.curves()) {
            if (c.text) {
                continue;
            }
            if (c.type == CurveType::Circle) {
                if (c.radius > 0.0 && x[m_radiusSlot.at(c.id)] < kGone) {
                    return c.id;
                }
            } else if (c.type == CurveType::Line || c.type == CurveType::Arc) {
                const Id a = c.type == CurveType::Line ? c.p1 : c.center, b = c.type == CurveType::Line ? c.p2 : c.p1;
                if (length(pointOf(sketch, b) - pointOf(sketch, a)) > kSome && length(now(b) - now(a)) < kGone) {
                    return c.id;
                }
            }
        }
        return 0;
    }

    int pointSlot(Id id) const { return m_pointSlot.at(id); }
    int radiusSlot(Id id) const {
        const auto it = m_radiusSlot.find(id);
        return it == m_radiusSlot.end() ? -1 : it->second;
    }

    Vec x;
    std::vector<int> column; // value slot -> Jacobian column (-1: fixed)
    std::vector<int> slotOf; // column -> value slot
    std::vector<Equation> eqs;

private:
    // Which side of the first line the second one of an angle lies on. The size of an angle alone is met
    // by the mirror image too, so a dimension driven close to 180 degrees and back could come back mirrored.
    struct Side {
        int a, b, p, q;
        double sign = 1.0;
    };
    std::vector<std::shared_ptr<Side>> m_sides;

    int P(Id id) const {
        const auto it = m_pointSlot.find(id);
        return it == m_pointSlot.end() ? -1 : it->second;
    }

    void add(Id constraint, std::vector<int> slots, Fn f) {
        // A value may be read twice (an arc's centre in both the tangent and the radius term); the
        // Jacobian must differentiate it once.
        std::sort(slots.begin(), slots.end());
        slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
        eqs.push_back({constraint, std::move(slots), std::move(f)});
    }

    // A pattern's copies, each held to its seed: moved along the pattern's directions, or turned about
    // its centre. A point its curve already holds in part (an arc's end on its circle, an ellipse's
    // minor half axis at right angles, its ends on it) is held only in what is left, so the copies
    // bring exactly as many equations as values.
    using Place = std::function<P2(const Vec&, P2)>;
    using Turn = std::function<P2(P2)>;
    void holdCopies(const Pattern& p) {
        std::vector<int> moveSlots;
        auto lineSlots = [&](Id along, int& a, int& b) {
            if (const Curve* k = along ? m_sketch.curve(along) : nullptr; k && k->type == CurveType::Line) {
                a = P(k->p1);
                b = P(k->p2);
                moveSlots.insert(moveSlots.end(), {a, a + 1, b, b + 1});
            }
        };
        int a1 = -1, b1 = -1, a2 = -1, b2 = -1, ce = -1;
        if (p.kind == PatternKind::Linear) {
            lineSlots(p.along, a1, b1);
            lineSlots(p.along2, a2, b2);
        } else if (m_sketch.point(p.center)) {
            ce = P(p.center);
            moveSlots.insert(moveSlots.end(), {ce, ce + 1});
        }
        const P2 fixed1{std::cos(p.angle), std::sin(p.angle)}, fixed2{std::cos(p.angle2), std::sin(p.angle2)};
        auto unit = [](const Vec& v, int a, int b, P2 fallback) {
            if (a < 0) {
                return fallback;
            }
            const double dx = v[b] - v[a], dy = v[b + 1] - v[a + 1], n = std::hypot(dx, dy);
            return n > 0.0 ? P2{dx / n, dy / n} : fallback;
        };
        const double step = patternStep(p);
        for (const PatternCopy& c : p.copies) {
            Place place;
            Turn turn;
            if (p.kind == PatternKind::Linear) {
                const double d1 = c.i * p.spacing, d2 = c.j * p.spacing2;
                place = [=](const Vec& v, P2 q) {
                    const P2 u = unit(v, a1, b1, fixed1), w = unit(v, a2, b2, fixed2);
                    return P2{q.x + u.x * d1 + w.x * d2, q.y + u.y * d1 + w.y * d2};
                };
                turn = [](P2 d) { return d; };
            } else {
                const double t = c.i * step, ct = std::cos(t), st = std::sin(t);
                place = [=](const Vec& v, P2 q) {
                    const double ox = ce >= 0 ? v[ce] : 0.0, oy = ce >= 0 ? v[ce + 1] : 0.0;
                    const double rx = q.x - ox, ry = q.y - oy;
                    return P2{ox + ct * rx - st * ry, oy + st * rx + ct * ry};
                };
                turn = [=](P2 d) { return P2{ct * d.x - st * d.y, st * d.x + ct * d.y}; };
            }
            for (size_t n = 0; n < p.seeds.size() && n < c.items.size(); ++n) {
                holdCopy(p.seeds[n], c.items[n], place, turn, moveSlots);
            }
        }
    }

    void holdCopy(Id seed, Id copy, const Place& place, const Turn& turn, const std::vector<int>& moveSlots) {
        // The copy's point where the instance puts the seed's.
        auto whole = [&](Id from, Id to) {
            const int f = P(from), t = P(to);
            if (f < 0 || t < 0) {
                return;
            }
            std::vector<int> slots = moveSlots;
            slots.insert(slots.end(), {f, f + 1, t, t + 1});
            add(0, slots, [place, f, t](const Vec& v) { return v[t] - place(v, {v[f], v[f + 1]}).x; });
            add(0, slots, [place, f, t](const Vec& v) { return v[t + 1] - place(v, {v[f], v[f + 1]}).y; });
        };
        // The copy's point on the ray from its centre the instance turns the seed's ray to.
        auto bearing = [&](Id fromCentre, Id from, Id toCentre, Id to) {
            const int fc = P(fromCentre), f = P(from), tc = P(toCentre), t = P(to);
            if (fc < 0 || f < 0 || tc < 0 || t < 0) {
                return;
            }
            std::vector<int> slots = moveSlots;
            slots.insert(slots.end(), {fc, fc + 1, f, f + 1, tc, tc + 1, t, t + 1});
            add(0, slots, [turn, fc, f, tc, t](const Vec& v) {
                const P2 want = turn({v[f] - v[fc], v[f + 1] - v[fc + 1]});
                const double x = v[t] - v[tc], y = v[t + 1] - v[tc + 1];
                return std::atan2(x * want.y - y * want.x, x * want.x + y * want.y) * std::hypot(want.x, want.y);
            });
        };
        const Curve* a = m_sketch.curve(seed);
        const Curve* b = m_sketch.curve(copy);
        if (!a || !b) {
            if (!a && !b && m_sketch.point(seed) && m_sketch.point(copy)) {
                whole(seed, copy);
            }
            return;
        }
        if (a->type != b->type || a->points.size() != b->points.size()) {
            return;
        }
        switch (a->type) {
        case CurveType::Line:
            whole(a->p1, b->p1);
            whole(a->p2, b->p2);
            break;
        case CurveType::Circle: {
            whole(a->center, b->center);
            const int ra = m_radiusSlot.at(a->id), rb = m_radiusSlot.at(b->id);
            add(0, {ra, rb}, [ra, rb](const Vec& v) { return v[rb] - v[ra]; });
            break;
        }
        case CurveType::Arc:
            whole(a->center, b->center);
            whole(a->p1, b->p1);
            bearing(a->center, a->p2, b->center, b->p2);
            break;
        case CurveType::Ellipse: {
            if (a->points.size() != 2) {
                break;
            }
            whole(a->center, b->center);
            whole(a->points[0], b->points[0]);
            const int fc = P(a->center), fm = P(a->points[1]), tc = P(b->center), tm = P(b->points[1]);
            add(0, {fc, fc + 1, fm, fm + 1, tc, tc + 1, tm, tm + 1}, [fc, fm, tc, tm](const Vec& v) {
                return std::hypot(v[tm] - v[tc], v[tm + 1] - v[tc + 1]) - std::hypot(v[fm] - v[fc], v[fm + 1] - v[fc + 1]);
            });
            if (hasEnds(*a) && hasEnds(*b)) {
                bearing(a->center, a->p1, b->center, b->p1);
                bearing(a->center, a->p2, b->center, b->p2);
            }
            break;
        }
        case CurveType::Conic:
            whole(a->p1, b->p1);
            whole(a->p2, b->p2);
            whole(a->points.at(0), b->points.at(0));
            break;
        case CurveType::Spline:
            for (size_t n = 0; n < a->points.size(); ++n) {
                whole(a->points[n], b->points[n]);
            }
            if (a->startHandle && b->startHandle) {
                whole(a->startHandle, b->startHandle);
            }
            if (a->endHandle && b->endHandle) {
                whole(a->endHandle, b->endHandle);
            }
            break;
        }
    }

    // Radius of a circle or arc as an expression, plus the values it reads.
    bool radius(const Curve* c, Fn& f, std::vector<int>& slots) const {
        if (!c || c->type == CurveType::Line) {
            return false;
        }
        if (c->type == CurveType::Circle) {
            const int r = m_radiusSlot.at(c->id);
            f = [r](const Vec& v) { return v[r]; };
            slots = {r};
        } else {
            const int ce = P(c->center), s = P(c->p1);
            f = [ce, s](const Vec& v) { return std::hypot(v[s] - v[ce], v[s + 1] - v[ce + 1]); };
            slots = {ce, ce + 1, s, s + 1};
        }
        return true;
    }

    // A spline as a function of the values: the slots of its points and handles, and how to make
    // the curve from them.
    struct SplineSlots {
        Curve shape;
        std::vector<int> points;
        int h1 = -1, h2 = -1;

        std::vector<int> slots() const {
            std::vector<int> out;
            for (int p : points) {
                out.push_back(p);
                out.push_back(p + 1);
            }
            for (int h : {h1, h2}) {
                if (h >= 0) {
                    out.push_back(h);
                    out.push_back(h + 1);
                }
            }
            return out;
        }
        BSpline make(const Vec& v) const {
            std::vector<P2> pts;
            pts.reserve(points.size());
            for (int p : points) {
                pts.push_back({v[p], v[p + 1]});
            }
            if (shape.type == CurveType::Conic && pts.size() == 3) {
                return makeConic(pts[0], pts[1], pts[2], shape.rho);
            }
            if (shape.type == CurveType::Ellipse && pts.size() >= 3) {
                const double minor = std::hypot(pts[2].x - pts[0].x, pts[2].y - pts[0].y);
                return pts.size() == 5 ? makeEllipse(pts[0], pts[1], minor, &pts[3], &pts[4]) : makeEllipse(pts[0], pts[1], minor);
            }
            const P2 a = h1 >= 0 ? P2{v[h1], v[h1 + 1]} : P2{}, b = h2 >= 0 ? P2{v[h2], v[h2 + 1]} : P2{};
            return makeSpline(shape, pts, h1 >= 0 ? &a : nullptr, h2 >= 0 ? &b : nullptr);
        }
    };

    // The slots a spline, an ellipse (centre, half axes, ends) or a conic (start, apex, end) is made
    // from, in the order SplineSlots::make reads them.
    SplineSlots splineSlots(const Curve& k) const {
        SplineSlots out;
        out.shape = k;
        std::vector<Id> from = k.points;
        if (k.type == CurveType::Ellipse) {
            from = {k.center, k.points.at(0), k.points.at(1)};
            if (hasEnds(k)) {
                from.insert(from.end(), {k.p1, k.p2});
            }
        } else if (k.type == CurveType::Conic) {
            from = {k.p1, k.points.at(0), k.p2};
        }
        for (Id p : from) {
            out.points.push_back(P(p));
        }
        out.h1 = k.startHandle ? P(k.startHandle) : -1;
        out.h2 = k.endHandle ? P(k.endHandle) : -1;
        return out;
    }

    // The direction a spline leaves its start (or arrives at its end) in, as an expression, plus the
    // values it reads. A control spline heads for its second control point, a fit spline for its
    // handle; a fit spline without a handle there takes it from the whole curve.
    void splineDirection(const Curve& k, bool atEnd, std::function<P2(const Vec&)>& f, std::vector<int>& slots) const {
        const size_t n = k.points.size();
        const int end = P(atEnd ? k.p2 : k.p1);
        int toward = -1;
        if (k.type == CurveType::Conic) { // its end tangents run through the apex
            toward = P(k.points.at(0));
        } else if (!k.fit && n >= 2) { // the knots are clamped: the curve heads for the next pole
            toward = P(atEnd ? k.points[n - 2] : k.points[1]);
        } else if (k.fit && (atEnd ? k.endHandle : k.startHandle)) {
            toward = P(atEnd ? k.endHandle : k.startHandle);
        }
        if (toward >= 0) {
            slots = {end, end + 1, toward, toward + 1};
            f = [end, toward, atEnd](const Vec& v) {
                const P2 d{v[toward] - v[end], v[toward + 1] - v[end + 1]};
                return atEnd ? d * -1.0 : d;
            };
            return;
        }
        const SplineSlots spline = splineSlots(k);
        slots = spline.slots();
        f = [spline, atEnd](const Vec& v) {
            const BSpline b = spline.make(v);
            return b.derivative(atEnd ? b.last() : b.first());
        };
    }

    static std::vector<int> join(std::initializer_list<std::vector<int>> parts) {
        std::vector<int> all;
        for (const auto& p : parts) {
            all.insert(all.end(), p.begin(), p.end());
        }
        return all;
    }

    void build(const Constraint& c) {
        const Sketch& s = m_sketch;
        const std::vector<Id>& r = c.refs;
        const Id id = c.id;
        const double value = c.value;
        auto line = [&s](Id i) {
            const Curve* k = s.curve(i);
            return k && k->type == CurveType::Line ? k : nullptr;
        };
        auto round = [&s](Id i) {
            const Curve* k = s.curve(i);
            return k && isRound(*k) ? k : nullptr;
        };
        auto spline = [&s](Id i) { // splines, ellipses and conics
            const Curve* k = s.curve(i);
            return k && isFreeform(*k) ? k : nullptr;
        };
        auto ellipse = [&s](Id i) {
            const Curve* k = s.curve(i);
            return k && k->type == CurveType::Ellipse && k->points.size() == 2 ? k : nullptr;
        };
        auto centred = [&s](Id i) { // circles, arcs and ellipses
            const Curve* k = s.curve(i);
            return k && (isRound(*k) || (k->type == CurveType::Ellipse && k->center)) ? k : nullptr;
        };
        auto isPoint = [&s](Id i) { return s.point(i) != nullptr; };
        auto pts = [](int a, int b) { return std::vector<int>{a, a + 1, b, b + 1}; };

        switch (c.type) {
        case ConstraintType::Coincident:
        case ConstraintType::Concentric: {
            int a = -1, b = -1;
            if (c.type == ConstraintType::Concentric && c.variant == 1 && r.size() == 2 && round(r[0]) && round(r[1]) &&
                round(r[0])->type == CurveType::Arc) {
                const Curve* k = round(r[0]);
                const int from = P(k->center), to = P(round(r[1])->center), p = P(k->p1), q = P(k->p2);
                add(id, join({pts(from, to), pts(p, q)}), [from, to, p, q](const Vec& v) {
                    const double x = v[q] - v[p], y = v[q + 1] - v[p + 1], chord = std::hypot(x, y);
                    return chord > 1e-300 ? ((v[to + 1] - v[from + 1]) * x - (v[to] - v[from]) * y) / chord : 0.0;
                });
                break;
            }
            if (c.type == ConstraintType::Coincident && r.size() == 2 && isPoint(r[0]) && isPoint(r[1])) {
                a = P(r[0]), b = P(r[1]);
            } else if (c.type == ConstraintType::Concentric && r.size() == 2 && centred(r[0]) && centred(r[1])) {
                a = P(centred(r[0])->center), b = P(centred(r[1])->center);
            }
            if (a >= 0 && b >= 0) {
                add(id, {a, b}, [a, b](const Vec& v) { return v[a] - v[b]; });
                add(id, {a + 1, b + 1}, [a, b](const Vec& v) { return v[a + 1] - v[b + 1]; });
            }
            break;
        }
        case ConstraintType::Horizontal:
        case ConstraintType::Vertical: {
            int a = -1, b = -1;
            if (r.size() == 1 && line(r[0])) {
                a = P(line(r[0])->p1), b = P(line(r[0])->p2);
            } else if (r.size() == 2 && isPoint(r[0]) && isPoint(r[1])) {
                a = P(r[0]), b = P(r[1]);
            }
            if (a >= 0) {
                const int o = c.type == ConstraintType::Horizontal ? 1 : 0;
                add(id, {a + o, b + o}, [a, b, o](const Vec& v) { return v[a + o] - v[b + o]; });
            }
            break;
        }
        case ConstraintType::Parallel:
        case ConstraintType::Perpendicular:
        case ConstraintType::Angle: {
            if (r.size() != 2 || !line(r[0]) || !line(r[1])) {
                break;
            }
            const int a = P(line(r[0])->p1), b = P(line(r[0])->p2), p = P(line(r[1])->p1), q = P(line(r[1])->p2);
            const ConstraintType type = c.type;
            const bool supplement = c.variant == 1;
            std::shared_ptr<Side> side;
            if (type == ConstraintType::Angle) {
                side = m_sides.emplace_back(std::make_shared<Side>(Side{a, b, p, q}));
            }
            add(id, join({pts(a, b), pts(p, q)}), [a, b, p, q, type, value, supplement, side](const Vec& v) {
                const double ux = v[b] - v[a], uy = v[b + 1] - v[a + 1];
                const double wx = v[q] - v[p], wy = v[q + 1] - v[p + 1];
                const double n = std::max(1e-300, std::hypot(ux, uy) * std::hypot(wx, wy));
                const double cross = (ux * wy - uy * wx) / n, dot = (ux * wx + uy * wy) / n;
                if (type == ConstraintType::Parallel) {
                    return cross;
                }
                if (type == ConstraintType::Perpendicular) {
                    return dot;
                }
                const double angle = std::atan2(side->sign * cross, dot);
                const double wanted = supplement ? std::numbers::pi - value : value;
                if (wanted < 0.0 || wanted > std::numbers::pi) {
                    return std::abs(angle) - wanted; // no two lines have such an angle
                }
                return std::remainder(angle - wanted, 2.0 * std::numbers::pi);
            });
            break;
        }
        case ConstraintType::Collinear: {
            if (r.size() != 2 || !line(r[0]) || !line(r[1])) {
                break;
            }
            const int a = P(line(r[0])->p1), b = P(line(r[0])->p2);
            for (Id pid : {line(r[1])->p1, line(r[1])->p2}) {
                const int p = P(pid);
                add(id, join({pts(a, b), {p, p + 1}}), [a, b, p](const Vec& v) { return lineDistance(v, a, b, p); });
            }
            break;
        }
        case ConstraintType::Equal: {
            if (r.size() != 2) {
                break;
            }
            if (line(r[0]) && line(r[1])) {
                const int a = P(line(r[0])->p1), b = P(line(r[0])->p2), p = P(line(r[1])->p1), q = P(line(r[1])->p2);
                add(id, join({pts(a, b), pts(p, q)}), [a, b, p, q](const Vec& v) {
                    return std::hypot(v[b] - v[a], v[b + 1] - v[a + 1]) - std::hypot(v[q] - v[p], v[q + 1] - v[p + 1]);
                });
            } else {
                Fn r1, r2;
                std::vector<int> s1, s2;
                if (radius(round(r[0]), r1, s1) && radius(round(r[1]), r2, s2)) {
                    add(id, join({s1, s2}), [r1, r2](const Vec& v) { return r1(v) - r2(v); });
                }
            }
            break;
        }
        case ConstraintType::Curvature: {
            // Tangent where the two meet, as Tangent has it, and bending alike there: the curvature
            // of each, taken leaving the joint, adds up to nothing (the one comes into the joint
            // bending as the other leaves it).
            const Curve* k0 = r.size() == 2 ? s.curve(r[0]) : nullptr;
            const Curve* k1 = r.size() == 2 ? s.curve(r[1]) : nullptr;
            if (!k0 || !k1 || !hasEnds(*k0) || !hasEnds(*k1) || !(isFreeform(*k0) || isFreeform(*k1))) {
                break;
            }
            const Id touch = touchPoint(*k0, *k1);
            if (!touch) {
                break;
            }
            Constraint tangent = c;
            tangent.type = ConstraintType::Tangent;
            build(tangent);
            const P2 at{s.point(touch)->x, s.point(touch)->y};
            auto bend = [&](const Curve& k, std::function<double(const Vec&)>& f, std::vector<int>& slots) {
                const Point* a = s.point(k.p1);
                const Point* b = s.point(k.p2);
                const bool atEnd = touch == k.p2 ||
                                   (touch != k.p1 && std::hypot(b->x - at.x, b->y - at.y) < std::hypot(a->x - at.x, a->y - at.y));
                const double sign = atEnd ? -1.0 : 1.0;
                if (k.type == CurveType::Line) {
                    f = [](const Vec&) { return 0.0; };
                    slots = {};
                } else if (k.type == CurveType::Arc) {
                    const int ce = P(k.center), p = P(k.p1);
                    slots = {ce, ce + 1, p, p + 1};
                    f = [ce, p, sign](const Vec& v) {
                        return sign / std::max(1e-300, std::hypot(v[p] - v[ce], v[p + 1] - v[ce + 1]));
                    };
                } else {
                    const SplineSlots spline = splineSlots(k);
                    slots = spline.slots();
                    f = [spline, atEnd, sign](const Vec& v) {
                        const BSpline bs = spline.make(v);
                        const double t = atEnd ? bs.last() : bs.first();
                        const P2 d1 = bs.derivative(t), d2 = bs.derivative(t, 2);
                        const double n = std::hypot(d1.x, d1.y);
                        return sign * (d1.x * d2.y - d1.y * d2.x) / std::max(1e-300, n * n * n);
                    };
                }
            };
            std::function<double(const Vec&)> f0, f1;
            std::vector<int> s0, s1;
            bend(*k0, f0, s0);
            bend(*k1, f1, s1);
            add(id, join({s0, s1}), [f0, f1](const Vec& v) { return f0(v) + f1(v); });
            break;
        }
        case ConstraintType::Tangent: {
            if (r.size() != 2) {
                break;
            }
            const Curve* k0 = s.curve(r[0]);
            const Curve* k1 = s.curve(r[1]);
            if (k0 && k1 && (spline(r[0]) || spline(r[1]))) {
                const Id touch = touchPoint(*k0, *k1);
                if (!touch) {
                    // A line touches an ellipse anywhere: the centre is as far from the line as the
                    // ellipse reaches across it, sqrt(a^2 (n.u)^2 + b^2 (n.v)^2).
                    const Curve* e = ellipse(r[0]) ? k0 : ellipse(r[1]) ? k1 : nullptr;
                    const Curve* l = line(r[0]) ? k0 : line(r[1]) ? k1 : nullptr;
                    if (e && l) {
                        const int a = P(l->p1), b = P(l->p2), ce = P(e->center), ma = P(e->points[0]), mi = P(e->points[1]);
                        add(id, join({pts(a, b), pts(ce, ma), {mi, mi + 1}}), [a, b, ce, ma, mi](const Vec& v) {
                            const double lx = v[b] - v[a], ly = v[b + 1] - v[a + 1];
                            const double ln = std::max(1e-300, std::hypot(lx, ly));
                            const double nx = -ly / ln, ny = lx / ln;
                            const double d = nx * (v[ce] - v[a]) + ny * (v[ce + 1] - v[a + 1]);
                            const double ux = v[ma] - v[ce], uy = v[ma + 1] - v[ce + 1];
                            const double au = std::max(1e-300, std::hypot(ux, uy));
                            const double bm = std::hypot(v[mi] - v[ce], v[mi + 1] - v[ce + 1]);
                            const double reachU = nx * ux + ny * uy, reachV = (ny * ux - nx * uy) / au * bm;
                            return std::abs(d) - std::hypot(reachU, reachV);
                        });
                    }
                    break;
                }
                const P2 at{s.point(touch)->x, s.point(touch)->y};
                auto direction = [&](const Curve& k, std::function<P2(const Vec&)>& f, std::vector<int>& slots) {
                    const Point* a = s.point(k.p1);
                    const Point* b = s.point(k.p2);
                    const bool atEnd = touch == k.p2 ||
                                       (touch != k.p1 && std::hypot(b->x - at.x, b->y - at.y) < std::hypot(a->x - at.x, a->y - at.y));
                    splineDirection(k, atEnd, f, slots);
                };
                // An ellipse's direction where it touches; a spline's or conic's at the end that does.
                const int tp = P(touch);
                auto heading = [&](const Curve& k, std::function<P2(const Vec&)>& f, std::vector<int>& slots) {
                    if (k.type == CurveType::Ellipse) {
                        const int ce = P(k.center), ma = P(k.points.at(0)), mi = P(k.points.at(1));
                        slots = {ce, ce + 1, ma, ma + 1, mi, mi + 1, tp, tp + 1};
                        f = [ce, ma, mi, tp](const Vec& v) { return ellipseTangent(v, ce, ma, mi, tp); };
                        return true;
                    }
                    if (!hasEnds(k)) {
                        return false;
                    }
                    direction(k, f, slots);
                    return true;
                };
                const Curve& sp = spline(r[0]) ? *k0 : *k1;
                const Curve& other = spline(r[0]) ? *k1 : *k0;
                std::function<P2(const Vec&)> d1;
                std::vector<int> s1;
                if (!heading(sp, d1, s1)) {
                    break;
                }
                if (isFreeform(other)) {
                    std::function<P2(const Vec&)> d2;
                    std::vector<int> s2;
                    if (!heading(other, d2, s2)) {
                        break;
                    }
                    add(id, join({s1, s2}), [d1, d2](const Vec& v) {
                        const P2 a = d1(v), b = d2(v);
                        return (a.x * b.y - a.y * b.x) / std::max(1e-300, std::hypot(a.x, a.y) * std::hypot(b.x, b.y));
                    });
                } else if (other.type == CurveType::Line) {
                    const int a = P(other.p1), b = P(other.p2);
                    add(id, join({s1, pts(a, b)}), [d1, a, b](const Vec& v) {
                        const P2 d = d1(v);
                        const double ux = v[b] - v[a], uy = v[b + 1] - v[a + 1];
                        return (d.x * uy - d.y * ux) / std::max(1e-300, std::hypot(d.x, d.y) * std::hypot(ux, uy));
                    });
                } else {
                    const int t = P(touch), ce = P(other.center);
                    add(id, join({s1, pts(t, ce)}), [d1, t, ce](const Vec& v) {
                        const P2 d = d1(v);
                        const double rx = v[t] - v[ce], ry = v[t + 1] - v[ce + 1];
                        return (d.x * rx + d.y * ry) / std::max(1e-300, std::hypot(d.x, d.y) * std::hypot(rx, ry));
                    });
                }
                break;
            }
            if (const Id touch = k0 && k1 ? touchPoint(*k0, *k1) : 0) {
                const int t = P(touch);
                if (line(r[0]) && round(r[1])) {
                    const int a = P(k0->p1), b = P(k0->p2), ce = P(k1->center);
                    add(id, join({pts(a, b), pts(t, ce)}), [a, b, t, ce](const Vec& v) {
                        const double ux = v[b] - v[a], uy = v[b + 1] - v[a + 1];
                        const double rx = v[t] - v[ce], ry = v[t + 1] - v[ce + 1];
                        return (ux * rx + uy * ry) / std::max(1e-300, std::hypot(ux, uy) * std::hypot(rx, ry));
                    });
                } else if (round(r[0]) && round(r[1])) {
                    const int c1 = P(k0->center), c2 = P(k1->center);
                    add(id, join({pts(t, c1), {c2, c2 + 1}}), [t, c1, c2](const Vec& v) {
                        const double ax = v[t] - v[c1], ay = v[t + 1] - v[c1 + 1];
                        const double bx = v[t] - v[c2], by = v[t + 1] - v[c2 + 1];
                        return (ax * by - ay * bx) / std::max(1e-300, std::hypot(ax, ay) * std::hypot(bx, by));
                    });
                }
                break;
            }
            Fn r2;
            std::vector<int> s2;
            if (line(r[0]) && radius(round(r[1]), r2, s2)) {
                const int a = P(line(r[0])->p1), b = P(line(r[0])->p2), ce = P(round(r[1])->center);
                add(id, join({pts(a, b), {ce, ce + 1}, s2}),
                    [a, b, ce, r2](const Vec& v) { return std::abs(lineDistance(v, a, b, ce)) - r2(v); });
            } else {
                Fn r1;
                std::vector<int> s1;
                if (radius(round(r[0]), r1, s1) && radius(round(r[1]), r2, s2)) {
                    const int c1 = P(round(r[0])->center), c2 = P(round(r[1])->center);
                    const bool inside = c.variant == 1;
                    add(id, join({pts(c1, c2), s1, s2}), [c1, c2, r1, r2, inside](const Vec& v) {
                        const double d = std::hypot(v[c2] - v[c1], v[c2 + 1] - v[c1 + 1]);
                        return inside ? d - std::abs(r1(v) - r2(v)) : d - (r1(v) + r2(v));
                    });
                }
            }
            break;
        }
        case ConstraintType::Midpoint: {
            if (r.size() != 2 || !isPoint(r[0]) || !line(r[1])) {
                break;
            }
            const int p = P(r[0]), a = P(line(r[1])->p1), b = P(line(r[1])->p2);
            for (int o : {0, 1}) {
                add(id, {p + o, a + o, b + o}, [p, a, b, o](const Vec& v) { return v[p + o] - 0.5 * (v[a + o] + v[b + o]); });
            }
            break;
        }
        case ConstraintType::PointOnCurve: {
            if (r.size() != 2 || !isPoint(r[0])) {
                break;
            }
            const int p = P(r[0]);
            if (line(r[1])) {
                const int a = P(line(r[1])->p1), b = P(line(r[1])->p2);
                add(id, join({pts(a, b), {p, p + 1}}), [a, b, p](const Vec& v) { return lineDistance(v, a, b, p); });
            } else if (const Curve* e = ellipse(r[1])) {
                if (r[0] == e->p1 || r[0] == e->p2 || r[0] == e->points[0] || r[0] == e->points[1]) {
                    break; // on it already
                }
                const int ce = P(e->center), ma = P(e->points[0]), mi = P(e->points[1]);
                add(id, join({pts(ce, ma), pts(mi, p)}), [ce, ma, mi, p](const Vec& v) { return ellipseOffset(v, ce, ma, mi, p); });
            } else if (const Curve* k = spline(r[1])) {
                if (r[0] == k->p1 || r[0] == k->p2 ||
                    (k->type == CurveType::Spline && std::find(k->points.begin(), k->points.end(), r[0]) != k->points.end())) {
                    break; // a spline's own point: a fit point is on it already, a control point need not be
                }
                // Signed distance from the curve (smooth through zero, unlike the plain distance).
                const SplineSlots sp = splineSlots(*k);
                add(id, join({sp.slots(), {p, p + 1}}), [sp, p](const Vec& v) {
                    const BSpline b = sp.make(v);
                    const P2 q{v[p], v[p + 1]};
                    const double t = b.closest(q);
                    const P2 c = b.at(t), d = b.derivative(t);
                    const double n = std::hypot(d.x, d.y);
                    const P2 off = q - c;
                    return n > 1e-300 ? (d.x * off.y - d.y * off.x) / n : std::hypot(off.x, off.y);
                });
            } else {
                Fn rr;
                std::vector<int> sr;
                if (radius(round(r[1]), rr, sr)) {
                    const int ce = P(round(r[1])->center);
                    add(id, join({pts(p, ce), sr}),
                        [p, ce, rr](const Vec& v) { return std::hypot(v[p] - v[ce], v[p + 1] - v[ce + 1]) - rr(v); });
                }
            }
            break;
        }
        case ConstraintType::Symmetric: {
            if (r.size() != 3 || !line(r[2])) {
                break;
            }
            const int a = P(line(r[2])->p1), b = P(line(r[2])->p2);
            Id first = r[0], second = r[1];
            if (line(first) && line(second)) { // each line's mirror image runs along the other; their ends stay free
                const int p = P(line(first)->p1), q = P(line(first)->p2), g = P(line(second)->p1), h = P(line(second)->p2);
                for (const int end : {p, q}) {
                    add(id, join({pts(p, q), pts(g, h), pts(a, b)}), [end, g, h, a, b](const Vec& v) {
                        const double dx = v[b] - v[a], dy = v[b + 1] - v[a + 1];
                        const double nn = std::max(1e-300, dx * dx + dy * dy);
                        const double off = 2.0 * (dx * (v[end + 1] - v[a + 1]) - dy * (v[end] - v[a])) / nn;
                        const double x = v[end] + off * dy, y = v[end + 1] - off * dx; // mirrored
                        const double ux = v[h] - v[g], uy = v[h + 1] - v[g + 1];
                        return (ux * (y - v[g + 1]) - uy * (x - v[g])) / std::max(1e-300, std::hypot(ux, uy));
                    });
                }
                break;
            }
            if (round(first) && round(second)) { // alike, with their centres symmetric
                Fn r1, r2;
                std::vector<int> s1, s2;
                if (!radius(round(first), r1, s1) || !radius(round(second), r2, s2)) {
                    break;
                }
                add(id, join({s1, s2}), [r1, r2](const Vec& v) { return r1(v) - r2(v); });
                first = round(first)->center, second = round(second)->center;
            }
            if (!isPoint(first) || !isPoint(second)) {
                break;
            }
            const int p = P(first), q = P(second);
            const auto slots = join({pts(p, q), pts(a, b)});
            if (c.variant != 1) add(id, slots, [p, q, a, b](const Vec& v) { // the midpoint of p and q lies on the axis
                const double mx = 0.5 * (v[p] + v[q]), my = 0.5 * (v[p + 1] + v[q + 1]);
                const double dx = v[b] - v[a], dy = v[b + 1] - v[a + 1];
                const double n = std::max(1e-300, std::hypot(dx, dy));
                return (dx * (my - v[a + 1]) - dy * (mx - v[a])) / n;
            });
            add(id, slots, [p, q, a, b](const Vec& v) {
                const double dx = v[b] - v[a], dy = v[b + 1] - v[a + 1];
                const double n = std::max(1e-300, std::hypot(dx, dy));
                return ((v[q] - v[p]) * dx + (v[q + 1] - v[p + 1]) * dy) / n;
            });
            break;
        }
        case ConstraintType::Fix: {
            if (r.size() != 1) {
                break;
            }
            std::vector<int> slots;
            if (isPoint(r[0])) {
                slots = {P(r[0]), P(r[0]) + 1};
            } else if (const Curve* k = s.curve(r[0])) {
                // A point the curve already keeps on itself (an arc's end on its circle, the end
                // of an ellipse's minor half axis at right angles to the major one, a partial
                // ellipse's ends on it) is held only along the curve: across it would say again
                // what the curve says, and the sketch would read as over defined.
                const std::vector<Id> own = pointsOf(*k);
                auto anchorOf = [&](Id pid) {
                    const size_t i = static_cast<size_t>(std::find(own.begin(), own.end(), pid) - own.begin());
                    return 2 * i + 1 < c.anchor.size() ? P2{c.anchor[2 * i], c.anchor[2 * i + 1]} : P2{};
                };
                for (size_t i = 0; i < own.size() && 2 * i + 1 < c.anchor.size(); ++i) {
                    const Id pid = own[i];
                    const P2 at{c.anchor[2 * i], c.anchor[2 * i + 1]};
                    std::optional<P2> along;
                    if (k->type == CurveType::Arc && pid == k->p2) {
                        along = perpendicular(at - anchorOf(k->center));
                    } else if (k->type == CurveType::Ellipse && k->points.size() == 2) {
                        const P2 ce = anchorOf(k->center), ma = anchorOf(k->points[0]);
                        if (pid == k->points[1]) {
                            along = perpendicular(ma - ce);
                        } else if (pid == k->p1 || pid == k->p2) {
                            const P2 mi = anchorOf(k->points[1]);
                            const Vec fixed{ce.x, ce.y, ma.x, ma.y, mi.x, mi.y, at.x, at.y};
                            along = ellipseTangent(fixed, 0, 2, 4, 6);
                        }
                    }
                    const int q = P(pid);
                    if (along && length(*along) > 1e-300) {
                        const P2 d = normalized(*along);
                        add(id, {q, q + 1}, [q, at, d](const Vec& v) { return (v[q] - at.x) * d.x + (v[q + 1] - at.y) * d.y; });
                    } else {
                        add(id, {q}, [q, x = at.x](const Vec& v) { return v[q] - x; });
                        add(id, {q + 1}, [q, y = at.y](const Vec& v) { return v[q + 1] - y; });
                    }
                }
                if (k->type == CurveType::Circle && 2 * own.size() < c.anchor.size()) {
                    const int slot = m_radiusSlot.at(k->id);
                    add(id, {slot}, [slot, target = c.anchor[2 * own.size()]](const Vec& v) { return v[slot] - target; });
                }
                break;
            }
            for (size_t i = 0; i < slots.size() && i < c.anchor.size(); ++i) {
                const int slot = slots[i];
                const double target = c.anchor[i];
                add(id, {slot}, [slot, target](const Vec& v) { return v[slot] - target; });
            }
            break;
        }
        case ConstraintType::Distance: {
            if (r.size() == 1 && line(r[0])) {
                const int a = P(line(r[0])->p1), b = P(line(r[0])->p2);
                add(id, pts(a, b), [a, b, value](const Vec& v) { return std::hypot(v[b] - v[a], v[b + 1] - v[a + 1]) - value; });
            } else if (r.size() == 2 && isPoint(r[0]) && isPoint(r[1])) {
                const int a = P(r[0]), b = P(r[1]);
                add(id, pts(a, b), [a, b, value](const Vec& v) { return std::hypot(v[b] - v[a], v[b + 1] - v[a + 1]) - value; });
            } else if (r.size() == 2 && (isPoint(r[0]) || line(r[0])) && line(r[1])) {
                const int p = isPoint(r[0]) ? P(r[0]) : P(line(r[0])->p1);
                const int a = P(line(r[1])->p1), b = P(line(r[1])->p2);
                add(id, join({pts(a, b), {p, p + 1}}),
                    [a, b, p, value](const Vec& v) { return std::abs(lineDistance(v, a, b, p)) - value; });
            } else if (Fn ra, rb; r.size() == 2 && round(r[0]) && round(r[1])) {
                std::vector<int> sa, sb;
                radius(round(r[0]), ra, sa);
                radius(round(r[1]), rb, sb);
                const double side = rb(x) - ra(x) < 0.0 ? -1.0 : 1.0; // the bigger one now stays the bigger
                add(id, join({sa, sb}), [ra, rb, side, value](const Vec& v) { return side * (rb(v) - ra(v)) - value; });
            }
            break;
        }
        case ConstraintType::HorizontalDistance:
        case ConstraintType::VerticalDistance: {
            if (r.size() != 2 || !isPoint(r[0]) || !isPoint(r[1])) {
                break;
            }
            const int a = P(r[0]), b = P(r[1]);
            const int o = c.type == ConstraintType::HorizontalDistance ? 0 : 1;
            // On the side the second point is now (to the right or above when level): |d| has no slope
            // where the points are level, and the solver would not move them apart.
            const double side = x[b + o] - x[a + o] < 0.0 ? -1.0 : 1.0;
            add(id, {a + o, b + o}, [a, b, o, side, value](const Vec& v) { return side * (v[b + o] - v[a + o]) - value; });
            break;
        }
        case ConstraintType::Radius:
        case ConstraintType::Diameter: {
            Fn rr;
            std::vector<int> sr;
            if (r.size() == 1 && radius(round(r[0]), rr, sr)) {
                const double k = c.type == ConstraintType::Diameter ? 2.0 : 1.0;
                add(id, sr, [rr, k, value](const Vec& v) { return k * rr(v) - value; });
            }
            break;
        }
        }
    }

    // A point the other constraints already put on both curves (a shared end point), or 0. Tangency
    // there must be written as "the radius is perpendicular to the line" (or "the centres and the
    // point are collinear"): distance-minus-radius has a zero gradient at such a point, which would
    // look like a missing equation to the solver and to the DOF count.
    Id touchPoint(const Curve& a, const Curve& b) const {
        auto ends = [](const Curve& c) { return hasEnds(c) ? std::vector<Id>{c.p1, c.p2} : std::vector<Id>{}; };
        auto related = [this](ConstraintType type, Id x, Id y) {
            for (const Constraint& k : m_sketch.constraints()) {
                if (k.id != m_skip && k.type == type && k.refs.size() == 2 &&
                    ((k.refs[0] == x && k.refs[1] == y) ||
                     (type == ConstraintType::Coincident && k.refs[0] == y && k.refs[1] == x))) {
                    return true;
                }
            }
            return false;
        };
        for (Id pa : ends(a)) {
            for (Id pb : ends(b)) {
                if (related(ConstraintType::Coincident, pa, pb)) {
                    return b.type == CurveType::Line ? pa : pb; // a point of the round curve is on its circle
                }
            }
        }
        for (Id pa : ends(a)) {
            if (related(ConstraintType::PointOnCurve, pa, b.id)) {
                return pa;
            }
        }
        for (Id pb : ends(b)) {
            if (related(ConstraintType::PointOnCurve, pb, a.id)) {
                return pb;
            }
        }
        return 0;
    }

    const Sketch& m_sketch;
    Id m_skip = 0;
    std::unordered_map<Id, int> m_pointSlot;
    std::unordered_map<Id, int> m_radiusSlot;
};

double maxAbs(const Eigen::VectorXd& f) { return f.size() ? f.cwiseAbs().maxCoeff() : 0.0; }

// Damped, weighted minimum-norm Gauss-Newton. `invWeight` per Jacobian column: small values make a
// value expensive to move. Returns true when every residual is within tolerance.
bool iterate(System& sys, const Eigen::VectorXd& invWeight, int maxIterations, double tolerance, int& iterations,
             double& residual) {
    const auto m = static_cast<Eigen::Index>(sys.eqs.size());
    Eigen::VectorXd f = sys.residuals(sys.x);
    residual = maxAbs(f);
    iterations = 0;
    if (m == 0 || residual < tolerance) {
        return residual < tolerance;
    }
    double lambda = 1e-9;
    Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> ldlt;
    Eigen::SparseMatrix<double> identity(m, m);
    identity.setIdentity();
    const Eigen::Index n = sys.variables();
    for (iterations = 1; iterations <= maxIterations; ++iterations) {
        const Eigen::SparseMatrix<double> j = sys.jacobian(sys.x);
        const Eigen::SparseMatrix<double> jw = j * invWeight.asDiagonal();
        // The step that meets the equations (to first order) changing the values least, weighted:
        // dx = W J^T y with (J W J^T + damping) y = -f. A value read by very many equations (a
        // pattern's seed, centre or line, which every copy reads) makes J W J^T dense; then the same
        // step comes from the larger but sparse system [-W^-1 J^T; J damping] [dx; y] = [0; -f].
        Eigen::VectorXd rowWeight = Eigen::VectorXd::Zero(m);
        Eigen::Index densest = 0;
        for (Eigen::Index c = 0; c < j.outerSize(); ++c) {
            densest = std::max<Eigen::Index>(densest, j.outerIndexPtr()[c + 1] - j.outerIndexPtr()[c]);
            for (Eigen::SparseMatrix<double>::InnerIterator it(j, c); it; ++it) {
                rowWeight[it.row()] += it.value() * it.value() * invWeight[c];
            }
        }
        const bool saddle = densest > 64;
        double scale = 1.0;
        for (Eigen::Index i = 0; i < m; ++i) {
            scale = std::max(scale, rowWeight[i]);
        }
        Eigen::SparseMatrix<double> a;
        std::vector<Eigen::Triplet<double>> kkt;
        if (saddle) {
            kkt.reserve(static_cast<size_t>(n + m + j.nonZeros()));
            for (Eigen::Index c = 0; c < n; ++c) {
                kkt.emplace_back(c, c, -1.0 / invWeight[c]);
                for (Eigen::SparseMatrix<double>::InnerIterator it(j, c); it; ++it) {
                    kkt.emplace_back(n + it.row(), c, it.value()); // the lower half is all LDLT reads
                }
            }
        } else {
            a = jw * j.transpose();
        }
        const double before = f.squaredNorm();
        bool accepted = false;
        for (int attempt = 0; attempt < 12 && !accepted; ++attempt) {
            Eigen::VectorXd dx;
            if (saddle) {
                std::vector<Eigen::Triplet<double>> t = kkt;
                for (Eigen::Index i = 0; i < m; ++i) {
                    t.emplace_back(n + i, n + i, lambda * scale);
                }
                Eigen::SparseMatrix<double> k(n + m, n + m);
                k.setFromTriplets(t.begin(), t.end());
                ldlt.compute(k);
                if (ldlt.info() != Eigen::Success) {
                    lambda *= 10.0;
                    continue;
                }
                Eigen::VectorXd rhs = Eigen::VectorXd::Zero(n + m);
                rhs.tail(m) = -f;
                dx = ldlt.solve(rhs).head(n);
            } else {
                const Eigen::SparseMatrix<double> damped = a + (lambda * scale) * identity;
                ldlt.compute(damped);
                if (ldlt.info() != Eigen::Success) {
                    lambda *= 10.0;
                    continue;
                }
                const Eigen::VectorXd y = ldlt.solve(-f);
                dx = jw.transpose() * y;
            }
            Vec trial = sys.x;
            for (Eigen::Index c = 0; c < dx.size(); ++c) {
                trial[sys.slotOf[c]] += dx[c];
            }
            const Eigen::VectorXd ft = sys.residuals(trial);
            if (ft.allFinite() && ft.squaredNorm() < before) {
                sys.x = std::move(trial);
                f = ft;
                lambda = std::max(lambda * 0.1, 1e-12);
                accepted = true;
            } else {
                lambda *= 10.0;
            }
        }
        residual = maxAbs(f);
        if (residual < tolerance) {
            return true;
        }
        if (!accepted) {
            return false; // stalled: no step reduces the error
        }
    }
    return false;
}

// The equations fall apart into blocks that share no value (two rectangles not related to each
// other), which can be solved and analysed on their own. From the values each equation reads; or,
// given the Jacobian, from the values each one changes with here (exact for a first-order analysis
// at this position, but a derivative can be zero by chance at one position, so not for solving).
using RowMajorJacobian = Eigen::SparseMatrix<double, Eigen::RowMajor>;
struct Blocks {
    std::vector<int> ofColumn; // per column: its block's id
    std::vector<int> ofRow;    // per equation: its block's id, -1 if it reads only fixed values
};

Blocks blocksOf(const System& sys, const RowMajorJacobian* jacobian = nullptr) {
    Blocks out;
    const int n = sys.variables();
    std::vector<int> parent(static_cast<size_t>(n));
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&parent](int c) {
        while (parent[static_cast<size_t>(c)] != c) {
            parent[static_cast<size_t>(c)] = parent[static_cast<size_t>(parent[static_cast<size_t>(c)])];
            c = parent[static_cast<size_t>(c)];
        }
        return c;
    };
    std::vector<int> first(sys.eqs.size(), -1);
    const auto join = [&](size_t i, int c) {
        if (c < 0) {
            return;
        }
        if (first[i] < 0) {
            first[i] = c;
        } else {
            parent[static_cast<size_t>(root(c))] = root(first[i]);
        }
    };
    for (size_t i = 0; i < sys.eqs.size(); ++i) {
        if (jacobian) {
            for (RowMajorJacobian::InnerIterator it(*jacobian, static_cast<Eigen::Index>(i)); it; ++it) {
                join(i, static_cast<int>(it.col()));
            }
        } else {
            for (const int slot : sys.eqs[i].slots) {
                join(i, sys.column[static_cast<size_t>(slot)]);
            }
        }
    }
    out.ofColumn.resize(static_cast<size_t>(n));
    for (int c = 0; c < n; ++c) {
        out.ofColumn[static_cast<size_t>(c)] = root(c);
    }
    out.ofRow.resize(sys.eqs.size());
    for (size_t i = 0; i < sys.eqs.size(); ++i) {
        out.ofRow[i] = first[i] < 0 ? -1 : out.ofColumn[static_cast<size_t>(first[i])];
    }
    return out;
}

struct Analysis {
    int rank = 0;
    std::vector<bool> free;      // per column
    std::vector<Id> redundant;
};

// Blocks with at least this many values are analysed with sparse factorisations; smaller ones
// with the dense pivoted QR, which is the more robust and, at that size, takes microseconds.
constexpr Eigen::Index kSparseAnalysisFrom = 256;

// Which values can move without changing any equation, to first order: those that the span of the independent
// equations does not reach all of. `qr` is that of J^T, J^T P = Q R; the part of value k in the span is as long
// as row k of Q's first columns, which is R11^-T times column k of J (`entries`, scaled as `qr` had them).
template <class Factors>
std::vector<bool> freeValues(const Factors& qr, const Eigen::SparseMatrix<double, Eigen::RowMajor>& transposed) {
    const Eigen::Index rank = qr.rank();
    const Eigen::SparseMatrix<double, Eigen::RowMajor> whole = qr.matrixR(); // its entries come unsorted
    const Eigen::SparseMatrix<double, Eigen::RowMajor> r = whole.topLeftCorner(rank, rank); // the diagonal first in each row
    std::vector<Eigen::Index> placeOf(static_cast<size_t>(transposed.cols()));
    const auto& order = qr.colsPermutation().indices();
    for (Eigen::Index k = 0; k < transposed.cols(); ++k) {
        placeOf[static_cast<size_t>(order(k))] = k;
    }
    std::vector<bool> free(static_cast<size_t>(transposed.rows()), true);
    std::vector<double> rest(static_cast<size_t>(rank), 0.0);
    for (Eigen::Index k = 0; k < transposed.rows(); ++k) {
        Eigen::Index first = rank;
        for (Eigen::SparseMatrix<double, Eigen::RowMajor>::InnerIterator it(transposed, k); it; ++it) {
            if (const Eigen::Index at = placeOf[static_cast<size_t>(it.col())]; at < rank) {
                rest[static_cast<size_t>(at)] = it.value();
                first = std::min(first, at);
            }
        }
        double reached = 0.0;
        for (Eigen::Index i = first; i < rank; ++i) {
            double& value = rest[static_cast<size_t>(i)];
            if (value == 0.0) {
                continue;
            }
            Eigen::SparseMatrix<double, Eigen::RowMajor>::InnerIterator it(r, i);
            const double part = value / it.value();
            value = 0.0;
            reached += part * part;
            for (++it; it; ++it) {
                rest[static_cast<size_t>(it.col())] -= it.value() * part;
            }
        }
        free[static_cast<size_t>(k)] = 1.0 - reached > 1e-7;
    }
    return free;
}

// The same, and which equations repeat earlier ones, by factorisations of J J^T: these take a hundredth of the
// time in a long outline. Nothing where that is not certain: J J^T is no longer sparse (a value read by very many
// equations), many equations are repeated, or one nearly is.
struct Quick {
    std::vector<bool> free;     // per value
    std::vector<int> dependent; // equations that the ones before them imply, in order
};
class QuickAnalysis {
public:
    using Sparse = Eigen::SparseMatrix<double>;
    // `transposed` is J^T, its columns of length 1, in creation order.
    explicit QuickAnalysis(const Sparse& transposed) : m_all(transposed) {}

    std::optional<Quick> run() {
        constexpr int kMostReaders = 64;
        const Eigen::SparseMatrix<double, Eigen::RowMajor> readers = m_all;
        for (Eigen::Index k = 0; k < readers.rows(); ++k) {
            if (readers.outerIndexPtr()[k + 1] - readers.outerIndexPtr()[k] > kMostReaders) {
                return std::nullopt;
            }
        }
        Quick out;
        if (!findDependent(out.dependent) || !blameNewest(out.dependent)) {
            return std::nullopt;
        }
        out.free = freeValues();
        return out;
    }

private:
    static constexpr double kClearly = 1e-11; // squared distance of an equation from the span of the others
    static constexpr double kRepeated = 1e-6; // distance, as the dense analysis's independence test

    // Factorises with the equations that are not in `without`; false if these are not independent either.
    bool factorise(const std::vector<int>& without) {
        m_kept.clear();
        std::vector<Eigen::Triplet<double>> entries;
        for (int c = 0; c < static_cast<int>(m_all.cols()); ++c) {
            if (std::find(without.begin(), without.end(), c) != without.end()) {
                continue;
            }
            for (Sparse::InnerIterator it(m_all, c); it; ++it) {
                entries.emplace_back(static_cast<int>(it.row()), static_cast<int>(m_kept.size()), it.value());
            }
            m_kept.push_back(c);
        }
        if (static_cast<Eigen::Index>(m_kept.size()) > m_all.rows()) {
            return false;
        }
        m_rows.resize(m_all.rows(), static_cast<Eigen::Index>(m_kept.size()));
        m_rows.setFromTriplets(entries.begin(), entries.end());
        const Sparse square = m_rows.transpose() * m_rows;
        m_factors.setShift(0.0);
        m_factors.compute(square);
        return m_factors.info() == Eigen::Success && m_factors.vectorD().minCoeff() > kClearly;
    }

    // Some equations that the rest imply, such that the rest are independent.
    bool findDependent(std::vector<int>& dependent) {
        if (factorise({})) {
            return true;
        }
        // With a little added to its diagonal the factorisation gets past an equation that is a sum of others;
        // it has no more than that little left there.
        constexpr double kLittle = 1e-14;
        constexpr size_t kMost = 32;
        const Sparse square = m_all.transpose() * m_all;
        m_factors.setShift(kLittle);
        m_factors.compute(square);
        if (m_factors.info() != Eigen::Success) {
            return false;
        }
        const Eigen::VectorXd pivots = m_factors.vectorD();
        for (int c = 0; c < static_cast<int>(m_all.cols()); ++c) {
            if (!(pivots[m_factors.permutationP().indices()(c)] > kClearly)) {
                dependent.push_back(c);
            }
        }
        return !dependent.empty() && dependent.size() <= kMost && factorise(dependent);
    }

    // The newest of those that make up a sum is the one that is too many.
    bool blameNewest(std::vector<int>& dependent) {
        constexpr int kMostSwaps = 200;
        int swaps = 0;
        for (size_t i = 0; i < dependent.size();) {
            const Eigen::VectorXd one = m_all.col(dependent[i]);
            Eigen::VectorXd shares = m_factors.solve(m_rows.transpose() * one);
            shares += m_factors.solve(m_rows.transpose() * (one - m_rows * shares));
            if ((one - m_rows * shares).norm() > kRepeated) {
                return false;
            }
            int newest = dependent[i];
            for (size_t k = 0; k < m_kept.size(); ++k) {
                if (std::abs(shares[static_cast<Eigen::Index>(k)]) > kRepeated) {
                    newest = std::max(newest, m_kept[k]);
                }
            }
            if (newest == dependent[i]) {
                ++i;
                continue;
            }
            dependent[i] = newest;
            if (++swaps > kMostSwaps || !factorise(dependent)) {
                return false;
            }
            i = 0;
        }
        std::sort(dependent.begin(), dependent.end());
        return true;
    }

    std::vector<bool> freeValues() const {
        constexpr double kFree = 1e-7;                       // squared length of what is free of a value
        constexpr double kSurely = 1e-5, kSurelyNot = 1e-11; // between these it is worked out more exactly
        const Eigen::Index n = m_rows.rows(), m = m_rows.cols();
        std::vector<bool> free(static_cast<size_t>(n), false);
        if (n == m) {
            return free;
        }
        const Eigen::SparseMatrix<double, Eigen::RowMajor> readers = m_rows;
        const Sparse lower = m_factors.matrixL().nestedExpression(); // without its diagonal of ones
        const Eigen::VectorXd pivots = m_factors.vectorD();
        const auto& placeOf = m_factors.permutationP().indices();
        std::vector<double> rest(static_cast<size_t>(m), 0.0);
        for (Eigen::Index k = 0; k < n; ++k) {
            Eigen::Index first = m;
            for (Eigen::SparseMatrix<double, Eigen::RowMajor>::InnerIterator it(readers, k); it; ++it) {
                const Eigen::Index at = placeOf(it.col());
                rest[static_cast<size_t>(at)] = it.value();
                first = std::min(first, at);
            }
            double reached = 0.0;
            for (Eigen::Index i = first; i < m; ++i) {
                const double part = rest[static_cast<size_t>(i)];
                if (part == 0.0) {
                    continue;
                }
                rest[static_cast<size_t>(i)] = 0.0;
                reached += part * part / pivots[i];
                for (Sparse::InnerIterator it(lower, i); it; ++it) {
                    if (it.row() > i) {
                        rest[static_cast<size_t>(it.row())] -= it.value() * part;
                    }
                }
            }
            double left = 1.0 - reached;
            if (left < kSurely && left > kSurelyNot) {
                Eigen::VectorXd off = Eigen::VectorXd::Unit(n, k);
                for (int pass = 0; pass < 3; ++pass) { // each takes out what is left of the span
                    off -= m_rows * m_factors.solve(m_rows.transpose() * off);
                }
                left = off.squaredNorm();
            }
            free[static_cast<size_t>(k)] = left > kFree;
        }
        return free;
    }

    Sparse m_all, m_rows;    // all equations; the independent ones
    std::vector<int> m_kept; // which these are
    Eigen::SimplicialLDLT<Sparse> m_factors;
};

// A large block (a big sketch joined into one system), sparse. A fully defined block costs one sparse
// factorisation, which gives its rank. Which values are free in another, and which equations are redundant when
// there are more than the rank, comes from a second one, of J^T (rows of J scaled to length 1). With redundant
// equations that is done in creation order without reordering: a column that adds nothing to those before it
// is an equation the earlier ones already imply, so the newest relation gets the blame, as in the
// dense analysis. Returns false if a factorisation fails (the caller then goes dense).
bool analyseLargeBlock(const RowMajorJacobian& j, const std::vector<int>& columns, const std::vector<Eigen::Index>& rows,
                       const std::vector<int>& local, Analysis& out, std::vector<Eigen::Index>& redundantRows) {
    const auto bn = static_cast<Eigen::Index>(columns.size());
    const auto bm = static_cast<Eigen::Index>(rows.size());
    std::vector<Eigen::Triplet<double>> entries;
    std::vector<double> rowLength(rows.size(), 0.0);
    for (Eigen::Index r = 0; r < bm; ++r) {
        for (RowMajorJacobian::InnerIterator it(j, rows[static_cast<size_t>(r)]); it; ++it) {
            entries.emplace_back(static_cast<int>(r), local[static_cast<size_t>(it.col())], it.value());
            rowLength[static_cast<size_t>(r)] += it.value() * it.value();
        }
    }
    std::vector<Eigen::Triplet<double>> transposed;
    transposed.reserve(entries.size());
    for (const Eigen::Triplet<double>& e : entries) {
        transposed.emplace_back(e.col(), e.row(), e.value() / std::sqrt(std::max(rowLength[static_cast<size_t>(e.row())], 1e-300)));
    }
    Eigen::SparseMatrix<double> jt(bn, bm);
    jt.setFromTriplets(transposed.begin(), transposed.end());
    jt.makeCompressed();
    const auto take = [&](Eigen::Index rank, const std::vector<bool>& free) {
        out.rank += static_cast<int>(rank);
        for (Eigen::Index k = 0; k < bn; ++k) {
            out.free[static_cast<size_t>(columns[static_cast<size_t>(k)])] = free[static_cast<size_t>(k)];
        }
    };
    if (const auto quick = QuickAnalysis(jt).run()) {
        take(bm - static_cast<Eigen::Index>(quick->dependent.size()), quick->free);
        for (const int r : quick->dependent) {
            redundantRows.push_back(rows[static_cast<size_t>(r)]);
        }
        return true;
    }
    Eigen::SparseMatrix<double> jb(bm, bn);
    jb.setFromTriplets(entries.begin(), entries.end());
    jb.makeCompressed();
    double largest = 0.0;
    for (Eigen::Index c = 0; c < bn; ++c) {
        largest = std::max(largest, jb.col(c).norm());
    }
    Eigen::SparseQR<Eigen::SparseMatrix<double>, Eigen::COLAMDOrdering<int>> qr;
    qr.setPivotThreshold(1e-9 * largest); // as the dense QR's threshold, relative to the largest column
    qr.compute(jb);
    if (qr.info() != Eigen::Success) {
        return false;
    }
    const Eigen::Index rank = qr.rank();
    std::vector<bool> free(static_cast<size_t>(bn), false);
    std::vector<Eigen::Index> dependent;
    if (rank < bm || rank < bn) {
        constexpr double kIndependent = 1e-6; // as the dense analysis's independence test
        if (rank < bm) {
            Eigen::SparseQR<Eigen::SparseMatrix<double>, Eigen::NaturalOrdering<int>> inOrder;
            inOrder.setPivotThreshold(kIndependent);
            inOrder.compute(jt);
            if (inOrder.info() != Eigen::Success) {
                return false;
            }
            const auto& order = inOrder.colsPermutation().indices();
            for (Eigen::Index k = inOrder.rank(); k < bm; ++k) {
                dependent.push_back(rows[static_cast<size_t>(order(k))]);
            }
            if (rank < bn) {
                free = freeValues(inOrder, jt);
            }
        } else {
            Eigen::SparseQR<Eigen::SparseMatrix<double>, Eigen::COLAMDOrdering<int>> across;
            across.setPivotThreshold(kIndependent);
            across.compute(jt);
            if (across.info() != Eigen::Success) {
                return false;
            }
            free = freeValues(across, jt);
        }
    }
    take(rank, free);
    redundantRows.insert(redundantRows.end(), dependent.begin(), dependent.end());
    return true;
}

Analysis analyse(System& sys) {
    Analysis out;
    const int n = sys.variables();
    const auto m = static_cast<Eigen::Index>(sys.eqs.size());
    out.free.assign(static_cast<size_t>(n), true);
    if (n == 0 || m == 0) {
        return out;
    }
    const RowMajorJacobian j = sys.jacobian(sys.x);

    // Each block on its own, so the dense work below grows with the size of a block, not the
    // cube of the whole sketch's.
    const Blocks blocks = blocksOf(sys, &j);
    struct Block {
        std::vector<int> columns;
        std::vector<Eigen::Index> rows; // in creation order
    };
    std::unordered_map<int, Block> groups;
    for (int c = 0; c < n; ++c) {
        groups[blocks.ofColumn[static_cast<size_t>(c)]].columns.push_back(c);
    }
    std::vector<std::pair<Eigen::Index, Id>> redundant; // (row, constraint)
    for (Eigen::Index i = 0; i < m; ++i) {
        const int b = blocks.ofRow[static_cast<size_t>(i)];
        if (b < 0) {
            redundant.emplace_back(i, sys.eqs[static_cast<size_t>(i)].constraint); // reads only fixed values
        } else {
            groups[b].rows.push_back(i);
        }
    }

    std::vector<int> local(static_cast<size_t>(n), -1);
    for (const auto& [key, block] : groups) {
        if (block.rows.empty()) {
            continue; // values no equation reads: free
        }
        const auto bn = static_cast<Eigen::Index>(block.columns.size());
        const auto bm = static_cast<Eigen::Index>(block.rows.size());
        for (Eigen::Index k = 0; k < bn; ++k) {
            local[static_cast<size_t>(block.columns[static_cast<size_t>(k)])] = static_cast<int>(k);
        }
        if (bn >= kSparseAnalysisFrom) {
            std::vector<Eigen::Index> rows;
            if (analyseLargeBlock(j, block.columns, block.rows, local, out, rows)) {
                for (const Eigen::Index i : rows) {
                    redundant.emplace_back(i, sys.eqs[static_cast<size_t>(i)].constraint);
                }
                continue;
            }
        }
        Eigen::MatrixXd jb = Eigen::MatrixXd::Zero(bm, bn);
        for (Eigen::Index r = 0; r < bm; ++r) {
            for (RowMajorJacobian::InnerIterator it(j, block.rows[static_cast<size_t>(r)]); it;
                 ++it) {
                jb(r, local[static_cast<size_t>(it.col())]) = it.value();
            }
        }

        // Rank and row space from a pivoted QR of J^T; a value is free if it has a component
        // outside the row space (it can move without changing any equation, to first order).
        Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qr(jb.transpose());
        qr.setThreshold(1e-9);
        const auto rank = static_cast<Eigen::Index>(qr.rank());
        out.rank += static_cast<int>(rank);
        const Eigen::MatrixXd q = Eigen::MatrixXd(qr.householderQ()).leftCols(rank);
        for (Eigen::Index k = 0; k < bn; ++k) {
            out.free[static_cast<size_t>(block.columns[static_cast<size_t>(k)])] = 1.0 - q.row(k).squaredNorm() > 1e-7;
        }

        // Redundant constraints: greedy, in creation order, so the newest relation gets the blame.
        if (rank < bm) {
            std::vector<Eigen::VectorXd> basis;
            for (Eigen::Index r = 0; r < bm; ++r) {
                Eigen::VectorXd v = jb.row(r).transpose();
                const double norm = v.norm();
                bool independent = false;
                if (norm > 1e-12) {
                    v /= norm;
                    for (int pass = 0; pass < 2; ++pass) {
                        for (const Eigen::VectorXd& b : basis) {
                            v -= v.dot(b) * b;
                        }
                    }
                    const double rest = v.norm();
                    if (rest > 1e-6) {
                        basis.push_back(v / rest);
                        independent = true;
                    }
                }
                if (!independent) {
                    const Eigen::Index i = block.rows[static_cast<size_t>(r)];
                    redundant.emplace_back(i, sys.eqs[static_cast<size_t>(i)].constraint);
                }
            }
        }
    }
    std::sort(redundant.begin(), redundant.end());
    for (const auto& [row, cid] : redundant) {
        if (cid != 0 && std::find(out.redundant.begin(), out.redundant.end(), cid) == out.redundant.end()) {
            out.redundant.push_back(cid);
        }
    }
    return out;
}

} // namespace

bool holdsAnything(const Sketch& sketch, const Constraint& c) {
    System sys(sketch, c.id);
    return sys.adds(c);
}

SolveResult solve(Sketch& sketch, const SolveOptions& options) {
    SolveResult result;
    std::vector<DragTarget> drags = options.moreDrags;
    if (options.dragPoint) {
        drags.push_back({options.dragPoint, options.dragX, options.dragY});
    }
    // A dragged seed starts under the pointer, its copies with it: otherwise every copy would pull
    // it back a little, a big pattern noticeably. Put back if the solve fails.
    std::vector<std::pair<Id, P2>> was;
    if (!sketch.patterns().empty()) {
        for (const DragTarget& d : drags) {
            if (Point* p = sketch.point(d.point); p && !p->fixed && !sketch.copyOf(d.point)) {
                was.push_back({d.point, {p->x, p->y}});
                p->x = d.x;
                p->y = d.y;
            }
        }
    }
    sketch.followDimensions();
    sketch.updatePatterns(); // copies in line with their seeds before they are held to them
    System sys(sketch, 0);

    Eigen::VectorXd invWeight = Eigen::VectorXd::Ones(sys.variables());
    for (const DragTarget& d : drags) {
        if (const Point* p = sketch.point(d.point); p && !p->fixed) {
            const int s = sys.pointSlot(d.point);
            sys.x[s] = d.x;
            sys.x[s + 1] = d.y;
            invWeight[sys.column[s]] = 1e-6; // stay under the pointer if at all possible
            invWeight[sys.column[s + 1]] = 1e-6;
        }
    }
    if (!drags.empty()) {
        sys.takeSides(); // a line dragged over another one is on its other side now
    }

    result.converged = iterate(sys, invWeight, options.maxIterations, options.tolerance, result.iterations, result.residual);
    if (result.converged && drags.empty()) {
        if (const Id gone = sys.collapsed(sketch)) {
            result.converged = false;
            result.status = SketchStatus::OverDefined;
            result.collapsed = gone;
            return result; // the relations hold only without that curve: the geometry stays as it was
        }
    }
    if (result.converged) {
        sys.writeBack(sketch);
        sketch.placeTexts(); // their letters follow where they start, or the curve they follow
    } else if (!was.empty()) {
        for (const auto& [id, at] : was) {
            sketch.point(id)->x = at.x;
            sketch.point(id)->y = at.y;
        }
        sketch.updatePatterns();
    }
    if (!options.analyse) {
        return result;
    }

    if (!result.converged) {
        // Name the constraints that cannot all hold: removing any one of them makes the block of
        // equations it is in solvable. The candidates are the constraints with an equation left
        // unmet (where the solver got stuck, what clashes carries the error; the rest of a block
        // is met), each tried on its blocks alone: clashes in two places are both found, and a big
        // sketch is not solved again whole for every constraint in it.
        result.status = SketchStatus::OverDefined;
        const Blocks blocks = blocksOf(sys);
        const Eigen::VectorXd f = sys.residuals(sys.x);
        std::unordered_map<Id, std::vector<int>> failedBlocksOf; // constraint -> blocks it fails in
        for (size_t i = 0; i < sys.eqs.size(); ++i) {
            if (std::abs(f[static_cast<Eigen::Index>(i)]) < options.tolerance) {
                continue;
            }
            std::vector<int>& list = failedBlocksOf[sys.eqs[i].constraint]; // empty: fails on fixed values alone
            if (const int b = blocks.ofRow[i]; b >= 0 && std::find(list.begin(), list.end(), b) == list.end()) {
                list.push_back(b);
            }
        }
        const auto blockOf = [&](const Equation& e) {
            for (const int slot : e.slots) {
                if (const int c = sys.column[static_cast<size_t>(slot)]; c >= 0) {
                    return blocks.ofColumn[static_cast<size_t>(c)];
                }
            }
            return -1;
        };
        for (const Constraint& c : sketch.constraints()) {
            const auto it = failedBlocksOf.find(c.id);
            if (it == failedBlocksOf.end() || (!c.driving && isDimension(c.type))) {
                continue;
            }
            bool solvable = true;
            for (const int b : it->second) {
                System trial(sketch, c.id);
                std::erase_if(trial.eqs, [&](const Equation& e) { return blockOf(e) != b; });
                int iterations = 0;
                double residual = 0.0;
                solvable = solvable && iterate(trial, Eigen::VectorXd::Ones(trial.variables()), 40, options.tolerance,
                                               iterations, residual);
            }
            if (solvable) {
                result.conflicting.push_back(c.id);
            }
        }
        return result;
    }

    const Analysis a = analyse(sys);
    result.dof = sys.variables() - a.rank;
    result.redundant = a.redundant;

    auto pointDefined = [&](Id id) {
        const int s = sys.pointSlot(id);
        const int cx = sys.column[s], cy = sys.column[s + 1];
        return (cx < 0 || !a.free[static_cast<size_t>(cx)]) && (cy < 0 || !a.free[static_cast<size_t>(cy)]);
    };
    for (const Point& p : sketch.points()) {
        if (pointDefined(p.id)) {
            result.defined.push_back(p.id);
        }
    }
    for (const Curve& c : sketch.curves()) {
        bool ok = true;
        for (Id pid : pointsOf(c)) {
            ok = ok && pointDefined(pid);
        }
        if (c.type == CurveType::Circle) {
            const int col = sys.column[sys.radiusSlot(c.id)];
            ok = ok && !a.free[static_cast<size_t>(col)];
        }
        if (ok) {
            result.defined.push_back(c.id);
        }
    }

    if (!result.redundant.empty()) {
        result.status = SketchStatus::OverDefined;
    } else {
        result.status = result.dof == 0 ? SketchStatus::FullyDefined : SketchStatus::UnderDefined;
    }
    return result;
}

} // namespace bl::sketch
