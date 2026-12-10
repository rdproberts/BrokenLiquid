#include "sketch/Spline.h"

#include <Eigen/Sparse>
#include <Eigen/SparseLU>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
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

// de Boor's algorithm on span k of a degree p curve over knots U, from the span's poles
// (the curve's poles k - p to k, in order).
P2 deBoor(int p, const double* U, P2* d, int k, double t) {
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

// Inserts knot u once (The NURBS Book, A5.1).
void insertKnot(BSpline& c, double u) {
    const int p = c.degree;
    std::vector<double>& U = c.knots;
    std::vector<P2>& P = c.poles;
    const int k = static_cast<int>(std::upper_bound(U.begin(), U.end(), u) - U.begin()) - 1;
    int s = 0;
    for (int i = k; i >= 0 && U[static_cast<size_t>(i)] == u; --i) {
        ++s;
    }
    std::vector<P2> Q(P.size() + 1);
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

P2 BSpline::at(double t) const {
    t = wrap(t);
    const int k = spanOf(knots, degree, static_cast<int>(poles.size()), t);
    P2 d[kMaxDegree + 1];
    for (int j = 0; j <= degree; ++j) {
        d[j] = poles[static_cast<size_t>(k - degree + j)];
    }
    return deBoor(degree, knots.data(), d, k, t);
}

P2 BSpline::derivative(double t, int order) const {
    t = wrap(t);
    int p = degree;
    int k = spanOf(knots, degree, static_cast<int>(poles.size()), t);
    P2 d[kMaxDegree + 1];
    for (int j = 0; j <= p; ++j) {
        d[j] = poles[static_cast<size_t>(k - p + j)];
    }
    const double* U = knots.data();
    for (int o = 0; o < order; ++o) {
        if (p == 0) {
            return {};
        }
        // Poles of the derivative curve, whose knots are these without the first and the last.
        for (int j = 0; j < p; ++j) {
            const int g = k - p + j;
            const double den = U[g + p + 1] - U[g + 1];
            d[j] = den > 0.0 ? (d[j + 1] - d[j]) * (p / den) : P2{};
        }
        ++U;
        --k;
        --p;
    }
    return deBoor(p, U, d, k, t);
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
    size_t best = 0;
    double bestD = 1e300;
    for (size_t i = 0; i < pts.size(); ++i) {
        const double d = lengthP(pts[i] - p);
        if (d < bestD) {
            bestD = d;
            best = i;
        }
    }
    const double period = last() - first();
    double lo = best > 0 ? ts[best - 1] : (closed ? ts[ts.size() - 2] - period : ts[0]);
    double hi = best + 1 < ts.size() ? ts[best + 1] : (closed ? ts[1] + period : ts.back());
    double t = ts[best];
    // Newton on (C(t) - p) . C'(t) = 0, kept between the neighbouring samples.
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
    if (lengthP(at(t) - p) > bestD) {
        t = ts[best];
    }
    return wrap(t);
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
    if (c.closed) {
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

std::shared_ptr<const BSpline> splineOf(const Sketch& s, const Curve& c) {
    std::vector<P2> pts;
    pts.reserve(c.points.size());
    for (Id id : c.points) {
        const Point* p = s.point(id);
        pts.push_back(p ? P2{p->x, p->y} : P2{});
    }
    std::optional<P2> h1, h2;
    if (const Point* p = c.startHandle ? s.point(c.startHandle) : nullptr) {
        h1 = P2{p->x, p->y};
    }
    if (const Point* p = c.endHandle ? s.point(c.endHandle) : nullptr) {
        h2 = P2{p->x, p->y};
    }
    if (!c.fit && c.points.size() < 64) {
        return std::make_shared<const BSpline>(makeSpline(c, pts, nullptr, nullptr)); // cheap to make
    }

    std::vector<double> key{c.fit ? 1.0 : 0.0, c.closed ? 1.0 : 0.0, static_cast<double>(c.degree),
                            h1 ? 1.0 : 0.0, h2 ? 1.0 : 0.0};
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
    auto made = std::make_shared<const BSpline>(makeSpline(c, pts, h1 ? &*h1 : nullptr, h2 ? &*h2 : nullptr));
    cache.emplace(h, Entry{std::move(key), made});
    return made;
}

BSpline segment(const BSpline& c, double a, double b) {
    BSpline x = c;
    const int p = c.degree;
    if (c.closed && b > c.last()) {
        // Unroll one more period, so the part can run on past the end.
        const int n = c.distinctPoles();
        const double period = c.last() - c.first();
        const size_t poles = c.poles.size(), knots = c.knots.size();
        for (int i = 0; i < n; ++i) {
            x.poles.push_back(c.poles[(poles + static_cast<size_t>(i)) % static_cast<size_t>(n)]);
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
