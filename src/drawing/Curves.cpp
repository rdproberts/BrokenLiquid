#include "drawing/Curves.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::drawing {
namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;

// `angle` brought into [0, 2 pi).
double wrapped(double angle) {
    angle = std::fmod(angle, kTwoPi);
    return angle < 0.0 ? angle + kTwoPi : angle;
}

P2 onCircle(P2 center, double radius, double angle) {
    return {center.x + radius * std::cos(angle), center.y + radius * std::sin(angle)};
}

} // namespace

void Box2::add(P2 p) {
    x0 = std::min(x0, p.x), y0 = std::min(y0, p.y), x1 = std::max(x1, p.x), y1 = std::max(y1, p.y);
}

void Box2::add(const Box2& b) {
    if (!b.isEmpty()) {
        add(P2{b.x0, b.y0});
        add(P2{b.x1, b.y1});
    }
}

Box2 Box2::grown(double by) const {
    if (isEmpty()) {
        return *this;
    }
    Box2 out;
    out.x0 = x0 - by, out.y0 = y0 - by, out.x1 = x1 + by, out.y1 = y1 + by;
    return out;
}

Box2 Box2::moved(P2 by) const { return placed(1.0, by); }

Box2 Box2::placed(double scale, P2 offset) const {
    if (isEmpty()) {
        return *this;
    }
    Box2 out;
    out.add(P2{x0, y0} * scale + offset);
    out.add(P2{x1, y1} * scale + offset);
    return out;
}

bool Box2::overlaps(const Box2& b, double tolerance) const {
    return !isEmpty() && !b.isEmpty() && b.x0 <= x1 + tolerance && b.x1 >= x0 - tolerance && b.y0 <= y1 + tolerance &&
           b.y1 >= y0 - tolerance;
}

Curve2 Curve2::line(P2 a, P2 b) {
    Curve2 c;
    c.a = a;
    c.b = b;
    return c;
}

Curve2 Curve2::arc(P2 center, double radius, double start, double sweep) {
    Curve2 c;
    c.type = Type::Arc;
    c.center = center;
    c.radius = radius;
    c.start = wrapped(start + 1e-13) - 1e-13; // not just short of a full turn
    c.sweep = std::clamp(sweep, 0.0, kTwoPi);
    c.a = onCircle(center, radius, c.start);
    c.b = onCircle(center, radius, c.start + c.sweep);
    return c;
}

Curve2 Curve2::circle(P2 center, double radius) { return arc(center, radius, 0.0, kTwoPi); }

Curve2 Curve2::polyline(std::vector<P2> points) {
    Curve2 c;
    c.type = Type::Polyline;
    c.points = std::move(points);
    if (!c.points.empty()) {
        c.a = c.points.front();
        c.b = c.points.back();
    }
    return c;
}

bool Curve2::isCircle() const { return type == Type::Arc && sweep > kTwoPi - 1e-6; }

Box2 Curve2::box() const {
    Box2 box;
    switch (type) {
    case Type::Line:
        box.add(a);
        box.add(b);
        break;
    case Type::Arc:
        box.add(a);
        box.add(b);
        for (int quarter = 0; quarter < 4; ++quarter) {
            const double angle = quarter * 0.5 * std::numbers::pi;
            if (wrapped(angle - start) <= sweep) {
                box.add(onCircle(center, radius, angle));
            }
        }
        break;
    case Type::Polyline:
        for (const P2& p : points) {
            box.add(p);
        }
        break;
    }
    return box;
}

double Curve2::length() const {
    switch (type) {
    case Type::Line: return sketch::length(b - a);
    case Type::Arc: return radius * sweep;
    case Type::Polyline: {
        double sum = 0.0;
        for (size_t i = 1; i < points.size(); ++i) {
            sum += sketch::length(points[i] - points[i - 1]);
        }
        return sum;
    }
    }
    return 0.0;
}

P2 Curve2::at(double t) const {
    switch (type) {
    case Type::Line: return a + (b - a) * t;
    case Type::Arc: return onCircle(center, radius, start + t * sweep);
    case Type::Polyline: {
        double left = t * length();
        for (size_t i = 1; i < points.size(); ++i) {
            const double step = sketch::length(points[i] - points[i - 1]);
            if (left <= step && step > 0.0) {
                return points[i - 1] + (points[i] - points[i - 1]) * (left / step);
            }
            left -= step;
        }
        return b;
    }
    }
    return a;
}

std::vector<P2> Curve2::tessellate(double deflection) const {
    switch (type) {
    case Type::Line: return {a, b};
    case Type::Polyline: return points;
    case Type::Arc: break;
    }
    const double ratio = std::clamp(1.0 - deflection / std::max(radius, 1e-9), 0.0, 1.0);
    const double step = std::clamp(2.0 * std::acos(ratio), 0.02, 0.5);
    const int n = std::max(2, static_cast<int>(std::ceil(sweep / step)));
    std::vector<P2> out;
    out.reserve(n + 1);
    for (int i = 0; i <= n; ++i) {
        out.push_back(onCircle(center, radius, start + sweep * i / n));
    }
    return out;
}

Curve2 Curve2::placed(double scale, P2 offset) const {
    Curve2 c = *this;
    c.a = a * scale + offset;
    c.b = b * scale + offset;
    c.center = center * scale + offset;
    c.radius = radius * scale;
    for (P2& p : c.points) {
        p = p * scale + offset;
    }
    return c;
}

Curve2 Curve2::part(double t0, double t1) const {
    switch (type) {
    case Type::Line: return line(at(t0), at(t1));
    case Type::Arc: return arc(center, radius, start + t0 * sweep, (t1 - t0) * sweep);
    case Type::Polyline: break;
    }
    const double total = length();
    std::vector<P2> out{at(t0)};
    double along = 0.0;
    for (size_t i = 1; i < points.size(); ++i) {
        along += sketch::length(points[i] - points[i - 1]);
        if (along > t0 * total + 1e-12 && along < t1 * total - 1e-12) {
            out.push_back(points[i]);
        }
    }
    out.push_back(at(t1));
    return polyline(std::move(out));
}

double segmentDistance(P2 p, P2 a, P2 b, P2* nearest) {
    const P2 d = b - a;
    const double len2 = sketch::dot(d, d);
    const double t = len2 > 0.0 ? std::clamp(sketch::dot(p - a, d) / len2, 0.0, 1.0) : 0.0;
    const P2 q = a + d * t;
    if (nearest) {
        *nearest = q;
    }
    return sketch::length(p - q);
}

double distanceTo(const Curve2& curve, P2 p, P2* nearest) {
    P2 best = curve.a;
    double distance = std::numeric_limits<double>::max();
    const auto consider = [&](P2 q) {
        if (const double d = sketch::length(p - q); d < distance) {
            distance = d;
            best = q;
        }
    };
    switch (curve.type) {
    case Curve2::Type::Line:
        distance = segmentDistance(p, curve.a, curve.b, &best);
        break;
    case Curve2::Type::Arc: {
        consider(curve.a);
        consider(curve.b);
        const P2 d = p - curve.center;
        if (const double angle = std::atan2(d.y, d.x); wrapped(angle - curve.start) <= curve.sweep) {
            consider(onCircle(curve.center, curve.radius, angle));
        }
        break;
    }
    case Curve2::Type::Polyline:
        for (size_t i = 1; i < curve.points.size(); ++i) {
            P2 q;
            segmentDistance(p, curve.points[i - 1], curve.points[i], &q);
            consider(q);
        }
        break;
    }
    if (nearest) {
        *nearest = best;
    }
    return distance;
}

namespace {

// Where the segment p -> q meets the circle, as fractions of the segment.
std::vector<double> segmentCircle(P2 p, P2 q, P2 center, double radius) {
    const P2 d = q - p, f = p - center;
    const double a = sketch::dot(d, d), b = 2.0 * sketch::dot(f, d), c = sketch::dot(f, f) - radius * radius;
    const double disc = b * b - 4.0 * a * c;
    std::vector<double> out;
    if (a > 0.0 && disc > 0.0) {
        for (const double sign : {-1.0, 1.0}) {
            if (const double t = (-b + sign * std::sqrt(disc)) / (2.0 * a); t > 0.0 && t < 1.0) {
                out.push_back(t);
            }
        }
    }
    return out;
}

} // namespace

std::vector<Curve2> clippedToCircle(const Curve2& curve, P2 center, double radius, bool inside) {
    std::vector<double> cuts{0.0, 1.0};
    if (curve.type == Curve2::Type::Line) {
        for (double t : segmentCircle(curve.a, curve.b, center, radius)) {
            cuts.push_back(t);
        }
    } else if (curve.type == Curve2::Type::Arc) {
        const P2 d = center - curve.center;
        const double dist = sketch::length(d);
        if (dist > 1e-12 && dist < radius + curve.radius && dist > std::abs(radius - curve.radius)) {
            const double to = std::atan2(d.y, d.x);
            const double half = std::acos(std::clamp(
                (dist * dist + curve.radius * curve.radius - radius * radius) / (2.0 * dist * curve.radius), -1.0, 1.0));
            for (const double angle : {to - half, to + half}) {
                if (const double t = wrapped(angle - curve.start) / curve.sweep; t > 0.0 && t < 1.0) {
                    cuts.push_back(t);
                }
            }
        }
    } else {
        const double total = curve.length();
        double along = 0.0;
        for (size_t i = 1; i < curve.points.size() && total > 0.0; ++i) {
            const double step = sketch::length(curve.points[i] - curve.points[i - 1]);
            for (double t : segmentCircle(curve.points[i - 1], curve.points[i], center, radius)) {
                cuts.push_back((along + t * step) / total);
            }
            along += step;
        }
    }
    std::sort(cuts.begin(), cuts.end());
    std::vector<Curve2> out;
    for (size_t i = 1; i < cuts.size(); ++i) {
        if (cuts[i] - cuts[i - 1] < 1e-9) {
            continue;
        }
        const P2 middle = curve.at(0.5 * (cuts[i - 1] + cuts[i]));
        if ((sketch::length(middle - center) <= radius) == inside) {
            out.push_back(curve.part(cuts[i - 1], cuts[i]));
        }
    }
    return out;
}

std::vector<Curve2> hatch(const std::vector<std::vector<P2>>& loops, double angle, double spacing) {
    std::vector<Curve2> out;
    if (spacing <= 0.0) {
        return out;
    }
    // Turned so that the hatch lines are horizontal.
    const double c = std::cos(angle), s = std::sin(angle);
    const auto turned = [c, s](P2 p) { return P2{p.x * c + p.y * s, -p.x * s + p.y * c}; };
    const auto back = [c, s](P2 p) { return P2{p.x * c - p.y * s, p.x * s + p.y * c}; };
    Box2 box;
    std::vector<std::vector<P2>> flat;
    for (const std::vector<P2>& loop : loops) {
        std::vector<P2>& f = flat.emplace_back();
        for (const P2& p : loop) {
            f.push_back(turned(p));
            box.add(f.back());
        }
    }
    if (box.isEmpty() || box.height() / spacing > 5000.0) {
        return out;
    }
    for (double row = std::ceil(box.y0 / spacing); row * spacing <= box.y1; row += 1.0) {
        const double y = row * spacing + 1e-7 * spacing; // not exactly through corners
        std::vector<double> xs;
        for (const std::vector<P2>& loop : flat) {
            for (size_t i = 0; i < loop.size(); ++i) {
                const P2 p = loop[i], q = loop[(i + 1) % loop.size()];
                if ((p.y <= y) != (q.y <= y)) {
                    xs.push_back(p.x + (y - p.y) / (q.y - p.y) * (q.x - p.x));
                }
            }
        }
        std::sort(xs.begin(), xs.end());
        for (size_t i = 1; i < xs.size(); i += 2) {
            if (xs[i] - xs[i - 1] > 1e-6) {
                out.push_back(Curve2::line(back({xs[i - 1], y}), back({xs[i], y})));
            }
        }
    }
    return out;
}

} // namespace bl::drawing
