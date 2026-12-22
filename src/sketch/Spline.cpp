#include "sketch/Spline.h"

#include <Eigen/Sparse>
#include <Eigen/SparseLU>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <numbers>
#include <optional>
#include <unordered_map>

namespace bl::sketch {

namespace {

constexpr int kMaxDegree = 5;

double dotP(P2 a, P2 b) { return a.x * b.x + a.y * b.y; }
double lengthP(P2 a) { return std::hypot(a.x, a.y); }

// The knot span k (knots[k] <= t < knots[k+1]) that holds t, for a curve with n poles of degree p:
// p <= k <= n - 1, the end of the range belonging to the last span that is not empty.
int spanOf(const std::vector<double>& U, int p, int n, double t) {
    if (t >= U[static_cast<size_t>(n)]) {
        int k = n - 1;
        while (k > p && U[static_cast<size_t>(k)] >= U[static_cast<size_t>(k) + 1]) {
            --k;
        }
        return k;
    }
    if (t <= U[static_cast<size_t>(p)]) {
        int k = p;
        while (k < n - 1 && U[static_cast<size_t>(k) + 1] <= U[static_cast<size_t>(p)]) {
            ++k;
        }
        return k;
    }
    const auto it = std::upper_bound(U.begin() + p, U.begin() + n, t);
    return static_cast<int>(it - U.begin()) - 1;
}

// The p + 1 basis functions that are not zero on span k, at t (The NURBS Book, A2.2).
void basis(const double* U, int k, int p, double t, double* N) {
    double left[kMaxDegree + 1] = {}, right[kMaxDegree + 1] = {};
    N[0] = 1.0;
    for (int j = 1; j <= p; ++j) {
        left[j] = t - U[k + 1 - j];
        right[j] = U[k + j] - t;
        double saved = 0.0;
        for (int r = 0; r < j; ++r) {
            const double den = right[r + 1] + left[j - r];
            const double temp = den != 0.0 ? N[r] / den : 0.0;
            N[r] = saved + right[r + 1] * temp;
            saved = left[j - r] * temp;
        }
        N[j] = saved;
    }
}

// A pole of a rational curve in homogeneous form: (w x, w y, w).
struct H {
    double x = 0.0, y = 0.0, w = 0.0;
};
H operator+(H a, H b) { return {a.x + b.x, a.y + b.y, a.w + b.w}; }
H operator-(H a, H b) { return {a.x - b.x, a.y - b.y, a.w - b.w}; }
H operator*(H a, double s) { return {a.x * s, a.y * s, a.w * s}; }

// de Boor's algorithm on span k of a degree p curve over knots U, from the span's poles
// (the curve's poles k - p to k, in order).
template <class T>
T deBoor(int p, const double* U, T* d, int k, double t) {
    for (int r = 1; r <= p; ++r) {
        for (int j = p; j >= r; --j) {
            const double lo = U[j + k - p];
            const double den = U[j + 1 + k - r] - lo;
            const double a = den > 0.0 ? (t - lo) / den : 0.0;
            d[j] = d[j - 1] * (1.0 - a) + d[j] * a;
        }
    }
    return d[p];
}

// Parameters for points the curve passes through: centripetal spacing (the square root of the
// distance between neighbours), scaled so each gap is one unit on average. A closed curve has a
// gap back to the first point, and its period is the number of points.
std::vector<double> parametersOf(const std::vector<P2>& pts, bool closed) {
    const size_t n = pts.size();
    const size_t gaps = closed ? n : n - 1;
    std::vector<double> d(gaps);
    double total = 0.0;
    for (size_t i = 0; i < gaps; ++i) {
        d[i] = std::sqrt(lengthP(pts[(i + 1) % n] - pts[i]));
        total += d[i];
    }
    if (!(total > 0.0)) {
        std::fill(d.begin(), d.end(), 1.0);
        total = static_cast<double>(gaps);
    }
    // Points on top of each other would give two equal parameters, and no curve through both.
    const double least = 1e-6 * total / static_cast<double>(gaps);
    total = 0.0;
    for (double& g : d) {
        g = std::max(g, least);
        total += g;
    }
    const double scale = static_cast<double>(gaps) / total;
    std::vector<double> u(n, 0.0);
    for (size_t i = 1; i < n; ++i) {
        u[i] = u[i - 1] + d[i - 1] * scale;
    }
    return u;
}

bool solveSystem(const std::vector<Eigen::Triplet<double>>& entries, int size, const std::vector<P2>& rhs,
                 std::vector<P2>& out) {
    Eigen::SparseMatrix<double> a(size, size);
    a.setFromTriplets(entries.begin(), entries.end());
    a.makeCompressed();
    Eigen::SparseLU<Eigen::SparseMatrix<double>> lu;
    lu.compute(a);
    if (lu.info() != Eigen::Success) {
        return false;
    }
    Eigen::MatrixXd b(size, 2);
    for (int i = 0; i < size; ++i) {
        b(i, 0) = rhs[static_cast<size_t>(i)].x;
        b(i, 1) = rhs[static_cast<size_t>(i)].y;
    }
    const Eigen::MatrixXd x = lu.solve(b);
    if (lu.info() != Eigen::Success || !x.allFinite()) {
        return false;
    }
    out.resize(static_cast<size_t>(size));
    for (int i = 0; i < size; ++i) {
        out[static_cast<size_t>(i)] = {x(i, 0), x(i, 1)};
    }
    return true;
}

BSpline polyline(const std::vector<P2>& pts, bool closed) {
    BSpline b;
    b.degree = 1;
    b.poles = pts;
    if (closed && !pts.empty()) {
        b.poles.push_back(pts.front());
    }
    while (b.poles.size() < 2) {
        b.poles.push_back(b.poles.empty() ? P2{} : b.poles.back());
    }
    b.knots = evenKnots(static_cast<int>(b.poles.size()), 1);
    return b;
}

// Open curve through the points; a handle fixes the second (or last but one) pole, which sets the
// direction and pull of the curve at that end (The NURBS Book 9.2.1 and 9.2.2).
BSpline interpolateOpen(const std::vector<P2>& pts, int degree, const P2* h1, const P2* h2) {
    const std::vector<double> u = parametersOf(pts, false);
    std::vector<double> w;
    if (h1) {
        w.push_back(u.front());
    }
    w.insert(w.end(), u.begin(), u.end());
    if (h2) {
        w.push_back(u.back());
    }
    const int n = static_cast<int>(w.size());
    const int p = std::min(degree, n - 1);
    BSpline b;
    b.degree = p;
    b.knots.assign(static_cast<size_t>(n + p + 1), u.front());
    for (int i = n; i <= n + p; ++i) {
        b.knots[static_cast<size_t>(i)] = u.back();
    }
    for (int j = 1; j <= n - p - 1; ++j) {
        double sum = 0.0;
        for (int i = j; i < j + p; ++i) {
            sum += w[static_cast<size_t>(i)];
        }
        b.knots[static_cast<size_t>(p + j)] = sum / p;
    }
    std::vector<Eigen::Triplet<double>> entries;
    std::vector<P2> rhs;
    double N[kMaxDegree + 1];
    for (size_t i = 0; i < pts.size(); ++i) {
        const int k = spanOf(b.knots, p, n, u[i]);
        basis(b.knots.data(), k, p, u[i], N);
        const int row = static_cast<int>(rhs.size());
        for (int r = 0; r <= p; ++r) {
            if (N[r] != 0.0) {
                entries.emplace_back(row, k - p + r, N[r]);
            }
        }
        rhs.push_back(pts[i]);
    }
    if (h1) {
        entries.emplace_back(static_cast<int>(rhs.size()), 1, 1.0);
        rhs.push_back(*h1);
    }
    if (h2) {
        entries.emplace_back(static_cast<int>(rhs.size()), n - 2, 1.0);
        rhs.push_back(*h2);
    }
    if (!solveSystem(entries, n, rhs, b.poles)) {
        return polyline(pts, false);
    }
    return b;
}

// Closed (periodic) curve through the points, with knots at the points' parameters.
BSpline interpolateClosed(const std::vector<P2>& pts, int p) {
    const std::vector<double> u = parametersOf(pts, true);
    const int n = static_cast<int>(pts.size());
    const double period = static_cast<double>(n);
    BSpline b;
    b.degree = p;
    b.closed = true;
    b.knots.resize(static_cast<size_t>(n + 2 * p + 1));
    for (int j = 0; j < n + 2 * p + 1; ++j) {
        const int idx = j - p;
        const int q = idx >= 0 ? idx / n : -((-idx + n - 1) / n);
        b.knots[static_cast<size_t>(j)] = u[static_cast<size_t>(idx - q * n)] + q * period;
    }
    std::vector<Eigen::Triplet<double>> entries;
    double N[kMaxDegree + 1];
    for (int i = 0; i < n; ++i) {
        const double t = u[static_cast<size_t>(i)];
        const int k = spanOf(b.knots, p, n + p, t);
        basis(b.knots.data(), k, p, t, N);
        for (int r = 0; r <= p; ++r) {
            if (N[r] != 0.0) {
                entries.emplace_back(i, (k - p + r) % n, N[r]); // duplicates are summed
            }
        }
    }
    std::vector<P2> q;
    if (!solveSystem(entries, n, pts, q)) {
        return polyline(pts, true);
    }
    b.poles = q;
    for (int i = 0; i < p; ++i) {
        b.poles.push_back(q[static_cast<size_t>(i % n)]);
    }
    return b;
}

bool usableKnots(const std::vector<double>& K, int n, int p) {
    if (static_cast<int>(K.size()) != n + p + 1) {
        return false;
    }
    for (size_t i = 0; i < K.size(); ++i) {
        if (!std::isfinite(K[i]) || (i > 0 && K[i] < K[i - 1])) {
            return false;
        }
    }
    for (int i = 1; i <= p; ++i) {
        if (K[static_cast<size_t>(i)] != K[0] || K[static_cast<size_t>(n + p - i)] != K.back()) {
            return false; // the ends must be clamped, so the curve starts and ends at its end poles
        }
    }
    if (!(K[static_cast<size_t>(p)] < K[static_cast<size_t>(n)])) {
        return false;
    }
    int run = 1;
    for (int i = p + 2; i < n; ++i) {
        run = K[static_cast<size_t>(i)] == K[static_cast<size_t>(i) - 1] ? run + 1 : 1;
        if (run > p) {
            return false;
        }
    }
    return true;
}

// Inserts knot u once into the knots U and poles P of a degree p curve (The NURBS Book, A5.1).
template <class T>
void insertKnot(int p, std::vector<double>& U, std::vector<T>& P, double u) {
    const int k = static_cast<int>(std::upper_bound(U.begin(), U.end(), u) - U.begin()) - 1;
    int s = 0;
    for (int i = k; i >= 0 && U[static_cast<size_t>(i)] == u; --i) {
        ++s;
    }
    std::vector<T> Q(P.size() + 1);
    for (int i = 0; i <= k - p; ++i) {
        Q[static_cast<size_t>(i)] = P[static_cast<size_t>(i)];
    }
    for (int i = std::max(1, k - p + 1); i <= k - s; ++i) {
        const double den = U[static_cast<size_t>(i + p)] - U[static_cast<size_t>(i)];
        const double a = den > 0.0 ? (u - U[static_cast<size_t>(i)]) / den : 0.0;
        Q[static_cast<size_t>(i)] = P[static_cast<size_t>(i)] * a + P[static_cast<size_t>(i - 1)] * (1.0 - a);
    }
    for (int i = k - s + 1; i <= static_cast<int>(P.size()); ++i) {
        Q[static_cast<size_t>(i)] = P[static_cast<size_t>(i - 1)];
    }
    U.insert(U.begin() + k + 1, u);
    P = std::move(Q);
}

// Inserts knot u once into a curve, rational or not.
void insertKnot(BSpline& c, double u) {
    if (c.weights.empty()) {
        insertKnot(c.degree, c.knots, c.poles, u);
        return;
    }
    std::vector<H> h(c.poles.size());
    for (size_t i = 0; i < h.size(); ++i) {
        h[i] = {c.poles[i].x * c.weights[i], c.poles[i].y * c.weights[i], c.weights[i]};
    }
    insertKnot(c.degree, c.knots, h, u);
    c.poles.resize(h.size());
    c.weights.resize(h.size());
    for (size_t i = 0; i < h.size(); ++i) {
        c.weights[i] = h[i].w;
        c.poles[i] = {h[i].x / h[i].w, h[i].y / h[i].w};
    }
}

int multiplicity(const std::vector<double>& U, double u) {
    return static_cast<int>(std::count(U.begin(), U.end(), u));
}

uint64_t hashOf(const std::vector<double>& key) {
    uint64_t h = 1469598103934665603ull;
    for (double v : key) {
        uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof bits);
        h = (h ^ bits) * 1099511628211ull;
    }
    return h;
}

} // namespace

std::vector<double> evenKnots(int poles, int degree) {
    std::vector<double> k(static_cast<size_t>(poles + degree + 1));
    for (int i = 0; i < poles + degree + 1; ++i) {
        k[static_cast<size_t>(i)] = std::clamp(i - degree, 0, poles - degree);
    }
    return k;
}

double BSpline::wrap(double t) const {
    const double a = first(), b = last();
    if (!closed) {
        return std::clamp(t, a, b);
    }
    const double period = b - a;
    double r = std::fmod(t - a, period);
    if (r < 0.0) {
        r += period;
    }
    return a + r;
}

namespace {

// The order-th derivative (0: the point) at t of the curve with these knots and n poles, pole(i)
// giving pole i (as P2, or as H for a rational curve).
template <class T, class Pole>
T evaluate(int degree, const std::vector<double>& knots, int n, double t, int order, const Pole& pole) {
    int p = degree;
    int k = spanOf(knots, degree, n, t);
    T d[kMaxDegree + 1];
    for (int j = 0; j <= p; ++j) {
        d[j] = pole(k - p + j);
    }
    const double* U = knots.data();
    for (int o = 0; o < order; ++o) {
        if (p == 0) {
            return T{};
        }
        // Poles of the derivative curve, whose knots are these without the first and the last.
        for (int j = 0; j < p; ++j) {
            const int g = k - p + j;
            const double den = U[g + p + 1] - U[g + 1];
            d[j] = den > 0.0 ? (d[j + 1] - d[j]) * (p / den) : T{};
        }
        ++U;
        --k;
        --p;
    }
    return deBoor(p, U, d, k, t);
}

} // namespace

P2 BSpline::at(double t) const {
    t = wrap(t);
    const int n = static_cast<int>(poles.size());
    if (weights.empty()) {
        return evaluate<P2>(degree, knots, n, t, 0, [this](int i) { return poles[static_cast<size_t>(i)]; });
    }
    const H h = evaluate<H>(degree, knots, n, t, 0, [this](int i) {
        const double w = weights[static_cast<size_t>(i)];
        return H{poles[static_cast<size_t>(i)].x * w, poles[static_cast<size_t>(i)].y * w, w};
    });
    return {h.x / h.w, h.y / h.w};
}

P2 BSpline::derivative(double t, int order) const {
    t = wrap(t);
    const int n = static_cast<int>(poles.size());
    if (weights.empty()) {
        return evaluate<P2>(degree, knots, n, t, order, [this](int i) { return poles[static_cast<size_t>(i)]; });
    }
    // C = A / w: C' = (A' - w' C) / w, C'' = (A'' - 2 w' C' - w'' C) / w.
    const auto pole = [this](int i) {
        const double w = weights[static_cast<size_t>(i)];
        return H{poles[static_cast<size_t>(i)].x * w, poles[static_cast<size_t>(i)].y * w, w};
    };
    const H h0 = evaluate<H>(degree, knots, n, t, 0, pole);
    const H h1 = evaluate<H>(degree, knots, n, t, 1, pole);
    const P2 c{h0.x / h0.w, h0.y / h0.w};
    const P2 d1 = (P2{h1.x, h1.y} - c * h1.w) * (1.0 / h0.w);
    if (order <= 1) {
        return order == 1 ? d1 : c;
    }
    const H h2 = evaluate<H>(degree, knots, n, t, 2, pole);
    return (P2{h2.x, h2.y} - d1 * (2.0 * h1.w) - c * h2.w) * (1.0 / h0.w);
}

int BSpline::spans() const {
    int count = 0;
    for (size_t k = static_cast<size_t>(degree); k < poles.size(); ++k) {
        count += knots[k] < knots[k + 1] ? 1 : 0;
    }
    return count;
}

void BSpline::sample(int perSpan, std::vector<P2>& points, std::vector<double>* params, int atLeast) const {
    points.clear();
    if (params) {
        params->clear();
    }
    const int n = std::max(1, spans());
    perSpan = std::max({1, perSpan, (atLeast + n - 1) / n});
    for (size_t k = static_cast<size_t>(degree); k < poles.size(); ++k) {
        const double a = knots[k], b = knots[k + 1];
        if (!(a < b)) {
            continue;
        }
        for (int i = 0; i < perSpan; ++i) {
            const double t = a + (b - a) * i / perSpan;
            points.push_back(at(t));
            if (params) {
                params->push_back(t);
            }
        }
    }
    points.push_back(at(last()));
    if (params) {
        params->push_back(last());
    }
}

double BSpline::closest(P2 p) const {
    std::vector<P2> pts;
    std::vector<double> ts;
    sample(8, pts, &ts, 32);
    const size_t n = pts.size();
    std::vector<double> dist(n);
    for (size_t i = 0; i < n; ++i) {
        dist[i] = lengthP(pts[i] - p);
    }
    const double period = last() - first();
    // Newton on (C(t) - p) . C'(t) = 0 from sample i, kept between the samples beside it.
    const auto newton = [&](double t, double lo, double hi) {
        for (int iter = 0; iter < 30; ++iter) {
            const P2 c = at(t) - p;
            const P2 d1 = derivative(t, 1);
            const P2 d2 = derivative(t, 2);
            const double f = dotP(c, d1);
            const double fp = dotP(d1, d1) + dotP(c, d2);
            if (!(fp > 0.0)) {
                break;
            }
            const double next = std::clamp(t - f / fp, lo, hi);
            const bool done = std::abs(next - t) < 1e-14 * (1.0 + std::abs(t));
            t = next;
            if (done) {
                break;
            }
        }
        return t;
    };
    const auto refine = [&](size_t i) {
        const double lo = i > 0 ? ts[i - 1] : (closed ? ts[n - 2] - period : ts[0]);
        const double hi = i + 1 < n ? ts[i + 1] : (closed ? ts[1] + period : ts.back());
        double best = ts[i], bestD = dist[i];
        const auto keep = [&](double t) {
            if (const double d = lengthP(at(t) - p); d < bestD) {
                best = t;
                bestD = d;
            }
        };
        keep(newton(ts[i], lo, hi));
        if (bestD > 1e-9 * (1.0 + lengthP(p))) {
            // At a corner of the curve the way on is not the way back: each side is tried from within.
            keep(newton(0.5 * (lo + ts[i]), lo, ts[i]));
            keep(newton(0.5 * (ts[i] + hi), ts[i], hi));
        }
        return best;
    };
    // From every sample nearer than those beside it: the nearest sample alone can be on the wrong
    // side of a curve that comes back on itself (two ends at one point, a loop).
    double best = ts[0], bestD = 1e300;
    for (size_t i = 0; i < n; ++i) {
        const double before = i > 0 ? dist[i - 1] : (closed && n > 2 ? dist[n - 2] : 1e300);
        const double after = i + 1 < n ? dist[i + 1] : (closed && n > 2 ? dist[1] : 1e300);
        if (dist[i] > before || dist[i] > after) {
            continue;
        }
        const double t = refine(i);
        const double d = lengthP(at(t) - p);
        if (d < bestD) {
            bestD = d;
            best = t;
        }
    }
    return wrap(best);
}

int effectiveDegree(const Curve& c, int handles) {
    const int n = static_cast<int>(c.points.size());
    if (c.fit) {
        const int want = c.degree >= 4 ? 5 : 3;
        if (c.closed) {
            return n >= 5 ? want : 3;
        }
        return std::max(1, std::min(want, n + handles - 1));
    }
    return std::max(1, std::min({std::clamp(c.degree, 1, kMaxDegree), n - 1}));
}

BSpline makeSpline(const Curve& c, const std::vector<P2>& pts, const P2* h1, const P2* h2) {
    const int n = static_cast<int>(pts.size());
    if (n < 2 || (c.closed && n < 3)) {
        return polyline(pts, false);
    }
    if (c.fit) {
        if (c.closed) {
            return interpolateClosed(pts, effectiveDegree(c));
        }
        return interpolateOpen(pts, effectiveDegree(c, (h1 ? 1 : 0) + (h2 ? 1 : 0)), h1, h2);
    }
    const int p = effectiveDegree(c);
    BSpline b;
    b.degree = p;
    b.poles = pts;
    if (c.closed && usableKnots(c.knots, n, p)) {
        const double start = c.knots[static_cast<size_t>(p)];
        b.knots = c.knots;
        for (double& k : b.knots) {
            k -= start;
        }
        const P2 gap = pts.back() - pts.front();
        b.closed = std::hypot(gap.x, gap.y) <= 1e-9 * (1.0 + std::hypot(pts.front().x, pts.front().y));
    } else if (c.closed) {
        b.closed = true;
        for (int i = 0; i < p; ++i) {
            b.poles.push_back(pts[static_cast<size_t>(i % n)]);
        }
        b.knots.resize(static_cast<size_t>(n + 2 * p + 1));
        for (int j = 0; j < n + 2 * p + 1; ++j) {
            b.knots[static_cast<size_t>(j)] = j - p;
        }
    } else if (usableKnots(c.knots, n, p)) {
        const double start = c.knots[static_cast<size_t>(p)];
        b.knots = c.knots;
        for (double& k : b.knots) {
            k -= start;
        }
    } else {
        b.knots = evenKnots(n, p);
    }
    return b;
}

BSpline makeEllipse(P2 center, P2 major, double minor, const P2* start, const P2* end) {
    const P2 d = major - center;
    const double a = lengthP(d);
    if (!(a > 1e-12) || !(minor > 1e-12) || !std::isfinite(a) || !std::isfinite(minor)) {
        return polyline({center, major}, false);
    }
    // The unit circle's eight poles (axis ends and corners of its square, the corners weighted
    // cos 45°), stretched onto the axes: an exact ellipse, a quarter per knot span.
    const P2 u = d * (1.0 / a), v{-u.y * minor, u.x * minor};
    const P2 ring[8] = {center + d, center + d + v, center + v, center - d + v,
                        center - d, center - d - v, center - v, center + d - v};
    BSpline b;
    b.degree = 2;
    b.closed = true;
    for (int i = 0; i < 10; ++i) {
        b.poles.push_back(ring[i % 8]);
        b.weights.push_back(i % 2 == 0 ? 1.0 : std::sqrt(0.5));
    }
    b.knots = {-1, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5};
    if (!start || !end) {
        return b;
    }
    // Where the ray from the centre through p meets the ellipse, as a parameter: the angle round the
    // stretched circle, a quarter per span, within one the inverse of the arc's rational map
    // (tan of half the angle from the span's middle runs evenly with the parameter).
    auto parameter = [&](P2 p) {
        const P2 q = p - center;
        double angle = std::atan2(dotP(q, v) / (minor * minor), dotP(q, u) / a);
        if (angle < 0.0) {
            angle += 2.0 * std::numbers::pi;
        }
        const double quarter = 0.5 * std::numbers::pi;
        const double span = std::min(3.0, std::floor(angle / quarter));
        const double within = angle - span * quarter;
        return span + 0.5 * (std::tan(0.5 * (within - 0.5 * quarter)) / std::tan(0.25 * quarter) + 1.0);
    };
    const double t0 = parameter(*start);
    double t1 = parameter(*end);
    if (t1 <= t0 + 1e-12) {
        t1 += 4.0;
    }
    return segment(b, t0, t1);
}

BSpline makeConic(P2 start, P2 apex, P2 end, double rho) {
    rho = std::clamp(std::isfinite(rho) ? rho : 0.5, 0.01, 0.99);
    BSpline b;
    b.degree = 2;
    b.poles = {start, apex, end};
    b.weights = {1.0, rho / (1.0 - rho), 1.0};
    b.knots = {0, 0, 0, 1, 1, 1};
    return b;
}

namespace {

// Curves made before, by what they were made from: the operations ask for the same one again and
// again while they cut and join it.
std::shared_ptr<const BSpline> cached(std::vector<double> key, const std::function<BSpline()>& make) {
    struct Entry {
        std::vector<double> key;
        std::shared_ptr<const BSpline> spline;
    };
    thread_local std::unordered_multimap<uint64_t, Entry> cache;
    const uint64_t h = hashOf(key);
    const auto range = cache.equal_range(h);
    for (auto it = range.first; it != range.second; ++it) {
        if (it->second.key == key) {
            return it->second.spline;
        }
    }
    if (cache.size() > 2048) {
        cache.clear();
    }
    auto made = std::make_shared<const BSpline>(make());
    cache.emplace(h, Entry{std::move(key), made});
    return made;
}

} // namespace

std::shared_ptr<const BSpline> splineOf(const Sketch& s, const Curve& c) {
    const auto at = [&s](Id id) {
        const Point* p = id ? s.point(id) : nullptr;
        return p ? P2{p->x, p->y} : P2{};
    };
    if (c.type == CurveType::Conic) {
        return std::make_shared<const BSpline>(makeConic(at(c.p1), c.points.empty() ? P2{} : at(c.points[0]), at(c.p2), c.rho));
    }
    if (c.type == CurveType::Ellipse) {
        const P2 center = at(c.center);
        const P2 major = c.points.empty() ? center : at(c.points[0]);
        const double minor = c.points.size() < 2 ? 0.0 : lengthP(at(c.points[1]) - center);
        if (!hasEnds(c)) {
            return std::make_shared<const BSpline>(makeEllipse(center, major, minor)); // cheap to make
        }
        const P2 a = at(c.p1), b = at(c.p2);
        return cached({static_cast<double>(c.type), center.x, center.y, major.x, major.y, minor, a.x, a.y, b.x, b.y},
                      [&] { return makeEllipse(center, major, minor, &a, &b); });
    }
    std::vector<P2> pts;
    pts.reserve(c.points.size());
    for (Id id : c.points) {
        pts.push_back(at(id));
    }
    std::optional<P2> h1, h2;
    if (c.startHandle && s.point(c.startHandle)) {
        h1 = at(c.startHandle);
    }
    if (c.endHandle && s.point(c.endHandle)) {
        h2 = at(c.endHandle);
    }
    if (!c.fit && c.points.size() < 64) {
        return std::make_shared<const BSpline>(makeSpline(c, pts, nullptr, nullptr)); // cheap to make
    }
    std::vector<double> key{static_cast<double>(c.type), c.fit ? 1.0 : 0.0, c.closed ? 1.0 : 0.0,
                            static_cast<double>(c.degree), h1 ? 1.0 : 0.0, h2 ? 1.0 : 0.0};
    key.reserve(key.size() + 2 * pts.size() + 4 + c.knots.size());
    for (const P2& p : pts) {
        key.push_back(p.x);
        key.push_back(p.y);
    }
    for (const auto& h : {h1, h2}) {
        if (h) {
            key.push_back(h->x);
            key.push_back(h->y);
        }
    }
    if (!c.fit) {
        key.insert(key.end(), c.knots.begin(), c.knots.end());
    }
    return cached(std::move(key), [&] { return makeSpline(c, pts, h1 ? &*h1 : nullptr, h2 ? &*h2 : nullptr); });
}

BSpline segment(const BSpline& c, double a, double b) {
    BSpline x = c;
    const int p = c.degree;
    if (c.clampedLoop() && b > c.last()) {
        // The loop once more after itself, the two meeting at a knot as many as the degree.
        const double period = c.last() - c.first();
        const size_t m = c.poles.size() - 1;
        x.poles.insert(x.poles.end(), c.poles.begin() + 1, c.poles.end());
        if (!c.weights.empty()) {
            x.weights.insert(x.weights.end(), c.weights.begin() + 1, c.weights.end());
        }
        x.knots.assign(c.knots.begin(), c.knots.begin() + static_cast<std::ptrdiff_t>(m) + 1);
        x.knots.insert(x.knots.end(), static_cast<size_t>(p), c.last());
        for (size_t i = static_cast<size_t>(p) + 1; i < c.knots.size(); ++i) {
            x.knots.push_back(c.knots[i] + period);
        }
    } else if (c.closed && b > c.last()) {
        // Unroll one more period, so the part can run on past the end.
        const int n = c.distinctPoles();
        const double period = c.last() - c.first();
        const size_t poles = c.poles.size(), knots = c.knots.size();
        for (int i = 0; i < n; ++i) {
            x.poles.push_back(c.poles[(poles + static_cast<size_t>(i)) % static_cast<size_t>(n)]);
            if (!c.weights.empty()) {
                x.weights.push_back(c.weights[(poles + static_cast<size_t>(i)) % static_cast<size_t>(n)]);
            }
        }
        for (int i = 0; i < n; ++i) {
            x.knots.push_back(x.knots[knots + static_cast<size_t>(i) - static_cast<size_t>(n)] + period);
        }
    }
    x.closed = false;
    a = std::clamp(a, x.first(), x.last());
    b = std::clamp(b, a, x.last());
    if (!(b - a > 1e-12 * std::max(1.0, x.last() - x.first()))) {
        const P2 pt = c.at(a);
        return polyline({pt, pt}, false);
    }
    // A cut a hair from a knot is made at the knot: two knots that close would make a span too
    // short for the kernel to take.
    const double close = 1e-9 * std::max(1.0, x.last() - x.first());
    for (double* u : {&a, &b}) {
        for (double k : x.knots) {
            if (std::abs(k - *u) < close) {
                *u = k;
                break;
            }
        }
    }
    for (double u : {a, b}) {
        while (multiplicity(x.knots, u) < p) {
            insertKnot(x, u);
        }
    }
    const auto& U = x.knots;
    const int lastA = static_cast<int>(std::upper_bound(U.begin(), U.end(), a) - U.begin()) - 1;
    const int firstB = static_cast<int>(std::lower_bound(U.begin(), U.end(), b) - U.begin());
    const int i0 = lastA - p, i1 = firstB - 1;
    BSpline out;
    out.degree = p;
    if (i0 < 0 || i1 >= static_cast<int>(x.poles.size()) || i1 - i0 < p) {
        return polyline({c.at(a), c.at(b)}, false);
    }
    out.poles.assign(x.poles.begin() + i0, x.poles.begin() + i1 + 1);
    if (!x.weights.empty()) {
        out.weights.assign(x.weights.begin() + i0, x.weights.begin() + i1 + 1);
    }
    out.knots.assign(static_cast<size_t>(p + 1), 0.0);
    for (int j = lastA + 1; j < firstB; ++j) {
        out.knots.push_back(U[static_cast<size_t>(j)] - a);
    }
    out.knots.insert(out.knots.end(), static_cast<size_t>(p + 1), b - a);
    if (out.knots.size() != out.poles.size() + static_cast<size_t>(p) + 1) {
        return polyline({c.at(a), c.at(b)}, false);
    }
    out.poles.front() = c.at(a); // exactly where the curve is, not a rounding away
    out.poles.back() = c.at(b);
    return out;
}

} // namespace bl::sketch
