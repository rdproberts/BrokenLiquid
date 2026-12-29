#include "route/PathMath.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace bl::route {
namespace {

using namespace detail;
constexpr double tiny = 1e-9;

struct Knot {
    Vector p;
    std::optional<Vector> tangent;
    size_t guide;
};

void bound(Path& path, size_t first, size_t from, size_t to) {
    for (size_t i = first; i < path.spans.size(); ++i) {
        path.spans[i].from = from;
        path.spans[i].to = to;
    }
}

void line(Path& path, const Vector& a, const Vector& b) {
    if ((a - b).norm() > tiny) path.spans.push_back({Span::Line, a, b});
}

void arc(Path& path, const Vector& a, const Vector& b, const Vector& centre, const Vector& normal, double angle) {
    Span s{Span::Arc, a, b};
    s.centre = centre;
    s.normal = normal;
    s.angle = angle;
    path.spans.push_back(s);
}

double lowerBound(const std::vector<Knot>& knots) {
    double total = 0;
    auto previous = knots.front().tangent;
    for (size_t i = 1; i < knots.size(); ++i) {
        const Vector chord = knots[i].p - knots[i - 1].p;
        if (previous) total += turn(*previous, chord);
        previous = knots[i].tangent;
        if (previous) total += turn(chord, *previous);
        else previous = chord;
    }
    return total;
}

// Score in units of the chord, independent of scale. Prefer low bending
// energy. Penalise extra turning and bends tighter than the requested one.
// Refine the two handle lengths independently, keeping the guide tangents.
Span cubic(const Vector& a, const Vector& b, const Vector& u, const Vector& v, double radius) {
    const double length = (b - a).norm();
    const Vector d = (b - a) / length;
    const double first = u.dot(d), last = v.dot(d);
    const double limit = radius > 0 ? length / radius : std::numeric_limits<double>::infinity();
    const double minimum = turn(u, d) + turn(d, v);
    Span s{Span::Cubic, Vector::Zero(), d};
    const auto cost = [&](double x, double y) {
        if (x < 0.055 || y < 0.055 || x > 1 || y > 1 || x * first + y * last > 0.99) return 1e100;
        s.control1 = x * u;
        s.control2 = d - y * v;
        double energy = 0, total = 0, peak = 0;
        constexpr int steps = 16;
        for (int i = 0; i <= steps; ++i) {
            const double t = double(i) / steps;
            const Vector speed = velocity(s, t);
            const double length2 = speed.squaredNorm();
            if (length2 < 1e-12) return 1e100;
            const double rate = speed.cross(acceleration(s, t)).norm() / length2;
            const double k = rate / std::sqrt(length2);
            const double weight = (i == 0 || i == steps ? 0.5 : 1.) / steps;
            total += rate * weight;
            energy += k * rate * weight;
            peak = std::max(peak, k);
        }
        const double excess = std::max(0., total - minimum);
        const double tight = std::max(0., peak - limit);
        return energy + 3 * excess * excess + 0.03 * peak * peak + 1000 * tight * tight;
    };
    double x = 1. / 3, y = x, best = cost(x, y);
    for (double step = 0.2; step > 0.0001; step *= 0.5) {
        const auto improve = [&](double h, double k) {
            const double test = cost(h, k);
            if (test < best) {
                x = h;
                y = k;
                best = test;
            }
        };
        const double h = x, k = y;
        improve(h + step, k + step);
        improve(h - step, k - step);
        improve(h - step, k);
        improve(h + step, k);
        improve(h, k - step);
        improve(h, k + step);
    }
    s.start = a;
    s.end = b;
    s.control1 = a + x * length * u;
    s.control2 = b - y * length * v;
    return s;
}

// A bend out of `u` at `a` that ends heading for `to`.
struct Bend {
    Vector end, centre, normal;
    double angle = 0;
};

std::optional<Bend> bendTo(const Vector& a, const Vector& u, const Vector& to, double radius) {
    const Vector d = to - a;
    const double along = d.dot(u);
    Vector side = d - along * u;
    const double across = side.norm();
    if (across < 1e-12 * d.norm()) {
        if (along >= 0) return Bend{a, a, u.unitOrthogonal(), 0};
        side = u.unitOrthogonal();
    } else {
        side /= across;
    }
    // In the plane of u and side the centre stands at (0, radius). The run is a tangent of the circle.
    const double up = across - radius, away = std::hypot(along, up);
    if (away < radius) return {};
    double angle = std::atan2(up, along) + std::atan2(radius, std::sqrt(away * away - radius * radius));
    if (angle < 0) angle += 2 * std::numbers::pi;
    if (angle > 1.5 * std::numbers::pi) return {}; // nearly a loop: rather a tight bend, which is reported
    const Vector centre = a + radius * side;
    return Bend{centre + radius * (std::sin(angle) * u - std::cos(angle) * side), centre, u.cross(side), angle};
}

struct Bends {
    Bend first, last; // the last one is walked from the far pin
    double radius = 0;
};

// Bend, straight run, bend. The run has to be a tangent of both circles, whose planes turn with it:
// each end is worked out from the other until neither moves.
std::optional<Bends> bends(const Vector& a, const Vector& b, const Vector& u, const Vector& v, double radius) {
    Bends r;
    r.radius = radius;
    const double close = 1e-12 * (b - a).norm();
    Vector target = b, reached = b, step = Vector::Zero();
    for (int i = 0; i < 200; ++i) {
        const bool ahead = target != reached;
        const auto first = bendTo(a, u, target, radius);
        const auto last = first ? bendTo(b, -v, first->end, radius) : std::nullopt;
        if (!last) {
            if (!ahead) return {};
            target = reached; // it went too far ahead
            continue;
        }
        const Vector next = last->end - target;
        r.first = *first;
        r.last = *last;
        if (next.norm() <= close) return r;
        target = reached = last->end;
        // Pins nearly along one line let the planes turn very slowly. Go to where the steps add up to.
        const double ratio = !ahead && step.squaredNorm() > 0 ? next.dot(step) / step.squaredNorm() : 0;
        if (i % 3 == 2 && ratio > 0 && ratio < 1) target += next * (ratio / (1 - ratio));
        step = ahead ? Vector::Zero() : next;
    }
    return {};
}

void smoothSpan(Path& path, const Vector& a, const Vector& b, const Vector& u, const Vector& v, double radius) {
    const Vector d = (b - a).normalized();
    if ((u - d).norm() < 1e-12 && (v - d).norm() < 1e-12) {
        line(path, a, b);
        return;
    }
    // A circle needs equal angles at each end and opposite lateral components.
    const Vector n = u.cross(d);
    if (n.norm() > 1e-7 && (u + v - 2 * d.dot(u) * d).norm() < 1e-11 && u.dot(d) >= 0) {
        const double r = (b - a).norm() / (2 * n.norm());
        arc(path, a, b, a + r * n.normalized().cross(u), n.normalized(), 2 * turn(u, d));
        return;
    }
    // Parallel pins offset sideways admit two equal turns. Their common tangent
    // at the midpoint reflects the pin direction in the chord.
    if (n.norm() > 1e-7 && (u - v).norm() < 1e-12 && u.dot(d) > 0) {
        const double r = (b - a).norm() / (4 * n.norm());
        const Vector shift = r * n.normalized().cross(u), mid = (a + b) / 2;
        arc(path, a, mid, a + shift, n.normalized(), 2 * turn(u, d));
        arc(path, mid, b, b - shift, -n.normalized(), 2 * turn(u, d));
        return;
    }
    // A cubic stands on the plane of its handles and comes to a point where a pin faces away from
    // where the wire goes. There, and wherever it bends too tightly, two bends with a straight run
    // between them keep the radius if there is room at all.
    const Span curve = cubic(a, b, u, v, radius);
    const double chord = (b - a).norm();
    const bool folded = n.norm() < 1e-10 && v.cross(d).norm() < 1e-10; // straight back over itself
    const double k = curvature(curve, worst(curve)), reached = folded ? 0 : k > 0 ? 1 / k : radius;
    if (reached >= std::max(radius * (1 - 1e-12), 0.02 * chord)) {
        path.spans.push_back(curve);
        return;
    }
    std::optional<Bends> best;
    for (const double wanted : {std::max(radius, 0.05 * chord), radius}) {
        if (!best && wanted > 0) best = bends(a, b, u, v, wanted);
    }
    if (!best) { // not enough room: as gentle as it goes
        double low = 0, high = std::max(radius, 0.05 * chord);
        for (int i = 0; i < 24; ++i) {
            const double mid = (low + high) / 2;
            if (auto found = bends(a, b, u, v, mid)) {
                best = found;
                low = mid;
            } else {
                high = mid;
            }
        }
    }
    if (!best || best->radius <= reached) {
        path.spans.push_back(curve);
        return;
    }
    if (best->first.angle > 1e-9) arc(path, a, best->first.end, best->first.centre, best->first.normal, best->first.angle);
    line(path, best->first.end, best->last.end);
    if (best->last.angle > 1e-9) arc(path, best->last.end, b, best->last.centre, -best->last.normal, best->last.angle);
}

void smooth(Path& path, std::vector<Knot> knots, double radius) {
    for (size_t i = 1; i + 1 < knots.size(); ++i) {
        if (knots[i].tangent) continue;
        const Vector before = (knots[i].p - knots[i - 1].p).normalized();
        const Vector after = (knots[i + 1].p - knots[i].p).normalized();
        const Vector sum = before + after;
        knots[i].tangent = sum.norm() < tiny ? before.unitOrthogonal() : sum.normalized();
    }
    const auto end = [radius](Knot& pin, const Knot& next, double sign) {
        if (pin.tangent) return;
        Vector d = sign * (next.p - pin.p).normalized();
        if (next.tangent) {
            const Vector side = *next.tangent - d * next.tangent->dot(d);
            // With a generous radius request, use the end tangent of the
            // circle through this chord. Ease towards it as space runs out.
            const double along = next.tangent->dot(d);
            const double weight = along < 0 ? 0 : std::min(1., 2 * radius * side.norm() / (next.p - pin.p).norm());
            const Vector natural = (d - 0.5 * side).normalized();
            d = ((1 - weight) * natural + weight * (along * d - side)).normalized();
        }
        pin.tangent = d;
    };
    end(knots.front(), knots[1], 1);
    end(knots.back(), knots[knots.size() - 2], -1);
    for (size_t i = 1; i < knots.size(); ++i) {
        const auto& a = knots[i - 1];
        const auto& b = knots[i];
        const auto first = path.spans.size();
        smoothSpan(path, a.p, b.p, *a.tangent, *b.tangent, radius);
        bound(path, first, a.guide, b.guide);
    }
}

void rounded(Path& path, const std::vector<Knot>& knots, double radius) {
    // Directed guides need a run on their axis. Construct its two corners
    // far enough out that rounding them still leaves the guide on the run.
    std::vector<Vector> points;
    std::vector<size_t> guides;
    size_t guide = 0;
    const auto push = [&](const Vector& p) {
        if (points.empty() || (points.back() - p).norm() > tiny) {
            points.push_back(p);
            guides.push_back(guide);
        }
    };
    for (size_t i = 0; i < knots.size(); ++i) {
        const auto& k = knots[i];
        guide = k.guide;
        const auto lead = [&](const Knot& other, double sign) {
            std::vector<Vector> corners;
            const Vector axis = sign * *k.tangent, d = other.p - k.p;
            const double t = turn(d, axis), away = std::min(t, std::numbers::pi / 2);
            // Looking straight at the other pin is not enough: the run comes from that pin's corner.
            if (t < tiny && (!other.tangent || turn(-d, -sign * *other.tangent) < tiny)) return corners;
            const double length = std::min(d.norm() * 0.4, std::max(d.norm() * 0.05, radius * std::max(0.5, std::tan(away / 2) * 1.5)));
            corners.push_back(k.p + length * axis);
            if (t > away) { // facing away: a second corner beside it, with room for both bends
                Vector side = d - d.dot(axis) * axis;
                // Exactly away: both ends of the run turn to the same side.
                side = side.norm() > 1e-9 * d.norm() ? side.normalized() : Vector(sign * d).unitOrthogonal();
                corners.push_back(corners.back() + 5. / 3 * length * side);
            }
            return corners;
        };
        if (k.tangent && i) {
            const auto corners = lead(knots[i - 1], -1);
            std::for_each(corners.rbegin(), corners.rend(), push);
        }
        push(k.p);
        if (k.tangent && i + 1 < knots.size()) std::ranges::for_each(lead(knots[i + 1], 1), push);
    }
    std::vector<double> trims(points.size());
    for (size_t i = 1; i + 1 < points.size(); ++i) {
        const double angle = turn(points[i] - points[i - 1], points[i + 1] - points[i]);
        if (angle > tiny && angle < std::numbers::pi - tiny) trims[i] = radius * std::tan(angle / 2);
    }
    // Adjacent arcs compete for a shared run. Shrink both in proportion.
    for (size_t i = 1; i < points.size(); ++i) {
        const double used = trims[i - 1] + trims[i], available = (points[i] - points[i - 1]).norm();
        if (used > available) {
            trims[i - 1] *= available / used;
            trims[i] *= available / used;
        }
    }
    Vector last = points.front();
    for (size_t i = 1; i + 1 < points.size(); ++i) {
        const auto& point = points[i];
        const Vector u = (point - points[i - 1]).normalized(), v = (points[i + 1] - point).normalized();
        const auto first = path.spans.size();
        if (trims[i] < tiny) {
            line(path, last, point);
            bound(path, first, guides[i - 1], guides[i]);
            last = point;
            continue;
        }
        const Vector a = point - trims[i] * u, b = point + trims[i] * v;
        const Vector normal = u.cross(v).normalized();
        const double angle = turn(u, v), r = trims[i] / std::tan(angle / 2);
        line(path, last, a);
        bound(path, first, guides[i - 1], guides[i]);
        arc(path, a, b, a + r * normal.cross(u), normal, angle);
        bound(path, path.spans.size() - 1, guides[i], guides[i]);
        last = b;
    }
    const auto first = path.spans.size();
    line(path, last, points.back());
    bound(path, first, guides[points.size() - 2], guides.back());
}

} // namespace

Path fit(std::span<const Guide> guides, Style style, double radius) {
    if (guides.size() < 2 || !std::isfinite(radius) || radius < 0) {
        throw std::invalid_argument("Give at least two points and a non-negative radius.");
    }
    std::vector<Knot> knots;
    for (size_t i = 0; i < guides.size(); ++i) {
        const auto& g = guides[i];
        if (!g.point.allFinite() || !std::isfinite(g.straight) || g.straight < 0 ||
            (g.straight > 0 && !g.direction) ||
            (g.direction && (!std::isfinite(g.direction->norm()) || g.direction->norm() < tiny))) {
            throw std::invalid_argument("Check the guide position, direction and straight length.");
        }
        auto tangent = g.direction;
        if (tangent) {
            tangent->normalize();
            if (i + 1 == guides.size()) *tangent *= -1;
        }
        if (i && (g.point - guides[i - 1].point).norm() <= tiny) {
            throw std::invalid_argument("Separate neighbouring guides.");
        }
        const auto add = [&](const Vector& point) {
            if (!knots.empty() && (point - knots.back().p).norm() <= tiny) {
                auto& previous = knots.back().tangent;
                if (previous && tangent && (*previous - *tangent).norm() > tiny) {
                    throw std::invalid_argument("The straight exits meet in different directions. Shorten one exit.");
                }
                if (tangent) previous = tangent;
                return;
            }
            knots.push_back({point, tangent, i});
        };
        if (g.straight > 0 && i) add(g.point - g.straight * *tangent);
        add(g.point);
        if (g.straight > 0 && i + 1 < guides.size()) add(g.point + g.straight * *tangent);
    }
    Path path;
    path.leastTurning = lowerBound(knots);
    if (style == Style::Straight) rounded(path, knots, radius);
    else smooth(path, knots, radius);
    if (path.spans.empty()) throw std::invalid_argument("The route has no length.");
    measure(path, radius);
    return path;
}

} // namespace bl::route
