#include "route/PathMath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace bl::route {
namespace detail {

double turn(const Vector& a, const Vector& b) {
    return std::atan2(a.cross(b).norm(), a.dot(b));
}

Vector position(const Span& s, double t) {
    if (t <= 0) return s.start;
    if (t >= 1) return s.end;
    if (s.kind == Span::Arc) return s.centre + Eigen::AngleAxisd(t * s.angle, s.normal) * (s.start - s.centre);
    const double u = 1 - t;
    if (s.kind == Span::Line) return u * s.start + t * s.end;
    return (u * u * u) * s.start + (3 * u * u * t) * s.control1 + (3 * u * t * t) * s.control2 + (t * t * t) * s.end;
}

Vector velocity(const Span& s, double t) {
    if (s.kind == Span::Line) return s.end - s.start;
    if (s.kind == Span::Arc) return s.angle * s.normal.cross(position(s, t) - s.centre);
    const double u = 1 - t;
    return 3 * (u * u * (s.control1 - s.start) + 2 * t * u * (s.control2 - s.control1) + t * t * (s.end - s.control2));
}

Vector acceleration(const Span& s, double t) {
    return 6 * ((1 - t) * ((s.control2 - s.control1) - (s.control1 - s.start)) +
                t * ((s.end - s.control2) - (s.control2 - s.control1)));
}

double curvature(const Span& s, double t) {
    if (s.kind == Span::Line) return 0;
    if (s.kind == Span::Arc) return 1 / (s.start - s.centre).norm();
    const Vector v = velocity(s, t);
    const double speed = v.norm();
    if (speed == 0) return std::numeric_limits<double>::infinity();
    return v.cross(acceleration(s, t)).norm() / (speed * speed * speed);
}

namespace {

// Each derivative splits the interval into monotone pieces. Include stationary
// zeros too. No reliance on a display sample landing close to a small bend.
using Poly = std::array<double, 8>;
double value(const Poly& a, int degree, double t) {
    double y = a[degree];
    while (degree > 0) y = y * t + a[--degree];
    return y;
}

struct Roots {
    std::array<double, 8> t{};
    int count = 0;

    void add(double x) {
        if (x > 0 && x < 1 && (!count || x - t[count - 1] > 1e-12) && count < 8) t[count++] = x;
    }
};

Roots roots(const Poly& a, int degree) {
    Roots result;
    while (degree && a[degree] == 0) --degree;
    if (!degree) return result;
    if (degree == 1) {
        result.add(-a[0] / a[1]);
        return result;
    }
    Poly derivative{};
    double scale = std::abs(a[0]);
    for (int i = 1; i <= degree; ++i) {
        derivative[i - 1] = i * a[i];
        scale += std::abs(a[i]);
    }
    const auto ends = roots(derivative, degree - 1);
    double start = 0, previous = a[0];
    for (int i = 0; i <= ends.count; ++i) {
        double low = start, high = i < ends.count ? ends.t[i] : 1;
        const double next = value(a, degree, high);
        start = high;
        if ((previous < 0 && next > 0) || (previous > 0 && next < 0)) {
            for (int k = 0; k < 44; ++k) {
                const double mid = (low + high) / 2;
                if ((value(a, degree, mid) > 0) == (previous > 0)) low = mid;
                else high = mid;
            }
            result.add((low + high) / 2);
        }
        if (std::abs(next) <= scale * 2e-14) result.add(start);
        previous = next;
    }
    return result;
}

std::array<Vector, 3> velocityTerms(const Span& s) {
    const Vector a = velocity(s, 0), b = acceleration(s, 0);
    return {a, b, velocity(s, 1) - a - b};
}

// For a cubic use adaptive parabolic integration. Split at least twice so
// narrow changes of speed near the two ends get compared independently.
template <class F>
double integrate(const F& f, double a, double b, double fa, double fm, double fb, double tol, int depth) {
    const double m = (a + b) / 2, fl = f((a + m) / 2), fr = f((m + b) / 2);
    const double coarse = (b - a) * (fa + 4 * fm + fb) / 6;
    const double fine = (b - a) * (fa + 4 * fl + 2 * fm + 4 * fr + fb) / 12;
    if (depth == 18 || (depth >= 2 && std::abs(fine - coarse) <= 15 * tol)) {
        return fine + (fine - coarse) / 15;
    }
    return integrate(f, a, m, fa, fl, fm, tol / 2, depth + 1) +
           integrate(f, m, b, fm, fr, fb, tol / 2, depth + 1);
}

double lengthTo(const Span& s, double t) {
    if (s.kind == Span::Line) return (s.end - s.start).norm() * t;
    if (s.kind == Span::Arc) return (s.start - s.centre).norm() * s.angle * t;
    const auto speed = [&](double x) { return velocity(s, x).norm(); };
    return integrate(speed, 0, t, speed(0), speed(t / 2), speed(t), (s.end - s.start).norm() * 1e-9, 0);
}

double turningOf(const Span& s) {
    if (s.kind != Span::Cubic) return s.angle;
    const auto rate = [&](double t) {
        const auto v = velocity(s, t);
        return v.cross(acceleration(s, t)).norm() / v.squaredNorm();
    };
    return integrate(rate, 0, 1, rate(0), rate(0.5), rate(1), 1e-8, 0);
}

double deviation(const Vector& a, const Vector& b, const Vector& p) {
    const Vector d = b - a;
    if (d.squaredNorm() == 0) return (p - a).norm();
    return (p - a - std::clamp((p - a).dot(d) / d.squaredNorm(), 0., 1.) * d).norm();
}

void draw(const Span& s, double low, double high, double tolerance, std::vector<Vector>& points) {
    const Vector a = points.back(), b = position(s, high);
    const double mid = (low + high) / 2;
    double error = 0;
    if (s.kind == Span::Arc) error = deviation(a, b, position(s, mid));
    if (s.kind == Span::Cubic) {
        // The two controls bound the whole subcurve by the convex hull property.
        const double k = (high - low) / 3;
        error = std::max(deviation(a, b, a + k * velocity(s, low)), deviation(a, b, b - k * velocity(s, high)));
    }
    if (points.size() >= 1'000'000 || mid == low || mid == high) throw std::length_error("Too many route samples.");
    if (error <= tolerance) points.push_back(b);
    else {
        draw(s, low, mid, tolerance, points);
        draw(s, mid, high, tolerance, points);
    }
}

} // namespace

double worst(const Span& s) {
    if (s.kind != Span::Cubic) return 0.5;
    // Squared curvature = |v x v'|^2 / |v|^6. The numerator and squared
    // speed are quartics. Their derivatives give a polynomial of degree seven.
    const auto v = velocityTerms(s);
    const Vector w[] = {v[0].cross(v[1]), 2 * v[0].cross(v[2]), v[1].cross(v[2])};
    Poly a{}, b{}, derivative{};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            a[i + j] += w[i].dot(w[j]);
            b[i + j] += v[i].dot(v[j]);
        }
    }
    for (int i = 0; i <= 4; ++i) {
        for (int j = 0; j <= 4; ++j) {
            if (i + j) derivative[i + j - 1] += (i - 3 * j) * a[i] * b[j];
        }
    }
    const auto candidates = roots(derivative, 7);
    double best = 0, high = curvature(s, 0);
    for (int i = 0; i <= candidates.count; ++i) {
        const double t = i == candidates.count ? 1 : candidates.t[i], k = curvature(s, t);
        if (k > high) {
            best = t;
            high = k;
        }
    }
    return best;
}

void measure(Path& path, double radius) {
    path.tightest = path.spans.front().at(0);
    const auto note = [&](const Sample& sample) {
        if (sample.radius < path.tightest.radius) path.tightest = sample;
        if (sample.radius + 1e-9 < radius || sample.radius == 0) path.tight.push_back(sample);
    };
    Vector last;
    for (auto& s : path.spans) {
        s.offset = path.length;
        s.length = lengthTo(s, 1);
        if (s.offset > 0) {
            const double corner = turn(last, velocity(s, 0));
            if (corner > 1e-8) {
                path.turning += corner;
                note({s.start, velocity(s, 0).normalized(), 0, s.offset});
            }
        }
        path.turning += turningOf(s);
        last = velocity(s, 1);
        note(s.at(worst(s)));
        path.length += s.length;
    }
}

} // namespace detail

Sample Span::at(double t) const {
    t = std::clamp(t, 0., 1.);
    const double k = detail::curvature(*this, t);
    return {detail::position(*this, t), detail::velocity(*this, t).normalized(),
            k > 0 ? 1 / k : std::numeric_limits<double>::infinity(), offset + detail::lengthTo(*this, t)};
}

Sample Path::at(double distance) const {
    if (spans.empty() || !std::isfinite(distance)) throw std::invalid_argument("Invalid distance or empty route.");
    distance = std::clamp(distance, 0., length);
    auto it = std::lower_bound(spans.begin(), spans.end(), distance,
                               [](const Span& s, double d) { return s.offset + s.length < d; });
    if (it == spans.end()) return spans.back().at(1);
    const double wanted = distance - it->offset;
    if (wanted >= it->length - 1e-12 && it + 1 != spans.end()) {
        auto end = it->at(1);
        const auto start = (it + 1)->at(0);
        end.radius = detail::turn(end.tangent, start.tangent) > 1e-8 ? 0 : std::min(end.radius, start.radius);
        return end;
    }
    double t = wanted / it->length;
    if (it->kind == Span::Cubic) {
        double lo = 0, hi = 1;
        for (int i = 0; i < 40; ++i) {
            const double error = detail::lengthTo(*it, t) - wanted;
            if (std::abs(error) <= 1e-10 * it->length) break;
            if (error < 0) lo = t;
            else hi = t;
            const double next = t - error / detail::velocity(*it, t).norm();
            t = lo < next && next < hi ? next : (lo + hi) / 2;
        }
    }
    return it->at(t);
}

Sample Path::nearest(const Vector& point) const {
    if (spans.empty() || !point.allFinite()) throw std::invalid_argument("Invalid point or empty route.");
    double best = std::numeric_limits<double>::infinity(), parameter = 0;
    const Span* found = &spans.front();
    for (const auto& s : spans) {
        const auto take = [&](double t) {
            const double d = (detail::position(s, t) - point).squaredNorm();
            if (d < best) {
                best = d;
                parameter = t;
                found = &s;
            }
        };
        const Vector delta = point - s.start;
        if (s.kind == Span::Line) {
            take(std::clamp(delta.dot(s.end - s.start) / s.length / s.length, 0., 1.));
        } else if (s.kind == Span::Arc) {
            const Vector a = s.start - s.centre, b = point - s.centre;
            double angle = std::atan2(s.normal.dot(a.cross(b)), a.dot(b));
            if (angle < 0) angle += 2 * std::numbers::pi; // an arc can go more than half way round
            take(0);
            take(1);
            if (angle > 0 && angle < s.angle) take(angle / s.angle);
        } else {
            const auto v = detail::velocityTerms(s);
            const Vector p[] = {-delta, v[0], v[1] / 2, v[2] / 3};
            detail::Poly derivative{};
            for (int i = 0; i <= 3; ++i) {
                for (int j = 0; j <= 2; ++j) derivative[i + j] += p[i].dot(v[j]);
            }
            const auto candidates = detail::roots(derivative, 5);
            take(0);
            for (int i = 0; i < candidates.count; ++i) take(candidates.t[i]);
            take(1);
        }
    }
    return at(found->at(parameter).distance);
}

std::vector<Vector> Path::polyline(double tolerance) const {
    if (!(tolerance > 0) || !std::isfinite(tolerance) || spans.empty()) throw std::invalid_argument("Invalid route tolerance.");
    std::vector<Vector> points{spans.front().start};
    for (const auto& s : spans) detail::draw(s, 0, 1, tolerance, points);
    return points;
}

} // namespace bl::route
