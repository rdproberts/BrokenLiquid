#include "planar/Neighbours.h"
#include "planar/Wide.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::planar {
namespace {

Length dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
Length cross(Point a, Point b) { return a.x * b.y - a.y * b.x; }

struct Vector {
    double x, y;
    Vector operator+(Vector p) const { return {x + p.x, y + p.y}; }
    Vector operator-(Vector p) const { return {x - p.x, y - p.y}; }
    Vector operator*(double k) const { return {x * k, y * k}; }
    Vector left() const { return {-y, x}; }
    Point rounded() const { return {std::llround(x), std::llround(y)}; }
};

Vector xy(Point p) { return {static_cast<double>(p.x), static_cast<double>(p.y)}; }

// Every stationary separation is |sqrt(N/D) - shift| less the two half widths.
// For a perpendicular N is a squared determinant, D the squared segment length.
// Keep the small remainder separate until *after* subtracting radii. Within
// floating point roundoff of an integer k, N - D*k*k gives its exact side.
struct Root {
    Length whole;
    double remainder;

    double value() const { return static_cast<double>(whole) + remainder; }
    double gap(Length shift, Length widths) const {
        const auto d = whole - shift;
        const auto base = static_cast<double>(std::abs(d) - widths);
        const double tail = d < 0 ? -remainder : d > 0 ? remainder : std::abs(remainder);
        const double result = base + tail;
        if (result == base && tail != 0) {
            return std::nextafter(base, base + std::copysign(1.0, tail));
        }
        return result;
    }
};

Root root(detail::Wide n, Length d = 1) {
    const double v = std::sqrt(n.value() / static_cast<double>(d));
    const auto k = std::llround(v);
    double rest = v - static_cast<double>(k);
    if (std::abs(rest) < 0.00001 && k != 0) {
        rest = (n - detail::product(k * k, d)).value() / static_cast<double>(d) / (v + static_cast<double>(k));
    }
    return {k, rest};
}

Root length(Point v) { return root({0, static_cast<detail::U>(dot(v, v))}); }

struct Spine {
    Point a, b;
    Length width;
    Point centre{};
    Length radius = 0;

    // Arcs run anticlockwise. Equal endpoints give a complete turn.
    bool includes(Point v) const {
        const auto u = a - centre, w = b - centre;
        const bool first = cross(u, v) >= 0, last = cross(v, w) >= 0;
        return a == b || (cross(u, w) < 0 ? first || last : first && last);
    }
    bool includes(Vector v) const {
        const auto u = xy(a - centre), w = xy(b - centre);
        const bool first = u.x * v.y >= u.y * v.x, last = v.x * w.y >= v.y * w.x;
        return a == b || (cross(a - centre, b - centre) < 0 ? first || last : first && last);
    }
};

Spine axis(const Arc& arc) {
    const Point a = arc.clockwise ? arc.end : arc.start, b = arc.clockwise ? arc.start : arc.end;
    const auto radius = length(a - arc.centre).whole;
    if (!radius || std::abs(radius - length(b - arc.centre).whole) > 2) { // as in Area::arcTrack
        throw std::invalid_argument("Choose both arc ends on the same circle.");
    }
    return {a, b, arc.halfWidth, arc.centre, radius};
}

template <typename Visit> void spines(const Shape& shape, Visit visit) {
    if (auto* l = std::get_if<Line>(&shape)) {
        visit(Spine{l->start, l->end, l->halfWidth});
    } else if (auto* c = std::get_if<Circle>(&shape)) {
        visit(Spine{c->centre, c->centre, c->radius});
    } else if (auto* arc = std::get_if<Arc>(&shape)) {
        visit(axis(*arc));
    } else {
        for (const auto& ring : std::get<Area>(shape).rings()) {
            Point last = ring.back();
            for (Point p : ring) {
                visit(Spine{last, p, 0});
                last = p;
            }
        }
    }
}

void check(Point p) {
    if (p.x < -kLimit || p.x > kLimit || p.y < -kLimit || p.y > kLimit) {
        throw std::out_of_range("Keep the whole shape within 1,000 mm of the origin on each axis.");
    }
}

Bounds expanded(Bounds box, Length margin) {
    if (margin < 0 || margin > 4 * kLimit) {
        throw std::invalid_argument("Choose a distance in the working range.");
    }
    const Point d{margin, margin};
    return {box.low - d, box.high + d};
}

struct Search {
    Distance best;

    void offer(Vector p, Vector q, Length first, Length second, Root measure, Length shift, bool reverse) {
        const double gap = measure.gap(shift, first + second);
        if (gap >= best.nm || best.nm == 0) return;
        const auto towards = q - p;
        const double size = std::hypot(towards.x, towards.y);
        if (gap <= 0) {
            const auto common = size == 0 ? p : p + towards * std::min(1.0, static_cast<double>(first) / size);
            best = {0, common.rounded(), common.rounded()};
        } else {
            if (size > 0) {
                p = p + towards * (static_cast<double>(first) / size);
                q = q - towards * (static_cast<double>(second) / size);
            }
            best = {gap, p.rounded(), q.rounded()};
            if (reverse) std::swap(best.first, best.second);
        }
    }

    void contact(Vector p) { best = {0, p.rounded(), p.rounded()}; }

    void endpoint(Point p, Length width, const Spine& s, bool reverse) {
        const auto delta = p - s.a;
        const auto v = s.b - s.a;
        if (s.radius) {
            const auto radial = p - s.centre;
            if (s.includes(radial) && radial != Point{}) {
                const auto d = length(radial);
                const auto q = xy(s.centre) + xy(radial) * (static_cast<double>(s.radius) / d.value());
                offer(xy(p), q, width, s.width, d, s.radius, reverse);
            }
        } else if (dot(delta, v) > 0 && dot(p - s.b, v) < 0) {
            const auto t = static_cast<double>(dot(delta, v)) / static_cast<double>(dot(v, v));
            const auto h = cross(v, delta);
            offer(xy(p), xy(s.a) + xy(v) * t, width, s.width, root(detail::product(h, h), dot(v, v)), 0, reverse);
            return;
        }
        offer(xy(p), xy(s.a), width, s.width, length(delta), 0, reverse);
        if (s.a != s.b) offer(xy(p), xy(s.b), width, s.width, length(p - s.b), 0, reverse);
    }

    void lineArc(const Spine& line, const Spine& arc, bool reverse) {
        const auto v = line.b - line.a, u = arc.centre - line.a;
        const auto n = dot(v, v);
        if (!n) return;
        const auto h = cross(v, u), along = dot(v, u);
        const auto foot = xy(line.a) + xy(v) * (static_cast<double>(along) / static_cast<double>(n));
        const auto h2 = detail::product(h, h);
        const auto r2 = detail::product(arc.radius * arc.radius, n);
        if (h2 >= r2) {
            const Point toward = h > 0 ? Point{v.y, -v.x} : Point{-v.y, v.x};
            if (along >= 0 && along <= n && arc.includes(toward)) {
                const auto q = xy(arc.centre) + xy(toward) * (static_cast<double>(arc.radius) / length(v).value());
                offer(foot, q, line.width, arc.width, root(h2, n), arc.radius, reverse);
            }
            return;
        }
        const double step = std::sqrt((r2 - h2).value());
        for (const double t : {static_cast<double>(along) - step, static_cast<double>(along) + step}) {
            if (t < 0 || t > static_cast<double>(n)) continue;
            const auto p = xy(line.a) + xy(v) * (t / static_cast<double>(n));
            if (arc.includes(p - xy(arc.centre))) contact(p);
        }
    }

    void arcs(const Spine& a, const Spine& b) {
        const auto v = b.centre - a.centre;
        if (v == Point{}) return; // concentric arcs have an end in common angle range
        const auto d = length(v);
        const auto unit = xy(v) * (1 / d.value());
        for (auto i : {-a.radius, a.radius}) {
            if (!a.includes(i > 0 ? v : Point{} - v)) continue;
            for (auto j : {-b.radius, b.radius}) {
                if (!b.includes(j > 0 ? v : Point{} - v)) continue;
                offer(xy(a.centre) + unit * static_cast<double>(i), xy(b.centre) + unit * static_cast<double>(j),
                      a.width, b.width, d, i - j, false);
            }
        }
        if (d.gap(0, a.radius + b.radius) >= 0 || d.gap(0, std::abs(a.radius - b.radius)) <= 0) return;
        const auto x = (static_cast<double>(dot(v, v)) + static_cast<double>(a.radius * a.radius - b.radius * b.radius)) / (2 * d.value());
        const double r = static_cast<double>(a.radius);
        const auto side = unit.left() * std::sqrt(std::max(0.0, (r - x) * (r + x)));
        const auto middle = xy(a.centre) + unit * x;
        for (auto p : {middle - side, middle + side}) {
            if (a.includes(p - xy(a.centre)) && b.includes(p - xy(b.centre))) contact(p);
        }
    }

    void pair(const Spine& a, const Spine& b) {
        if (best.nm == 0) return;
        endpoint(a.a, a.width, b, false);
        if (a.b != a.a) endpoint(a.b, a.width, b, false);
        if (a.a == a.b && !a.radius) return;
        endpoint(b.a, b.width, a, true);
        if (b.b != b.a) endpoint(b.b, b.width, a, true);
        if (best.nm == 0) return;
        if (a.radius && b.radius) {
            arcs(a, b);
        } else if (a.radius) {
            lineArc(b, a, true);
        } else if (b.radius) {
            lineArc(a, b, false);
        } else {
            auto v = a.b - a.a, w = b.b - b.a;
            auto side = [](Length i, Length j) { return (i < 0 && j > 0) || (j < 0 && i > 0); };
            if (side(cross(v, b.a - a.a), cross(v, b.b - a.a)) &&
                side(cross(w, a.a - b.a), cross(w, a.b - b.a))) {
                const auto t = static_cast<double>(cross(b.a - a.a, w)) / static_cast<double>(cross(v, w));
                contact(xy(a.a) + xy(v) * t);
            }
        }
    }
};

} // namespace

Bounds bounds(const Shape& shape) {
    if (const auto* area = std::get_if<Area>(&shape)) return area->bounds();
    if (const auto* arc = std::get_if<Arc>(&shape)) {
        check(arc->centre);
        check(arc->start);
        check(arc->end);
    }
    Bounds box;
    spines(shape, [&](const Spine& s) {
        check(s.a);
        check(s.b);
        box.add(s.a);
        box.add(s.b);
        if (s.radius) {
            const Length r = s.radius;
            for (auto p : {Point{r, 0}, Point{0, r}, Point{-r, 0}, Point{0, -r}}) {
                if (s.includes(p)) box.add(s.centre + p);
            }
        }
        box = expanded(box, s.width);
        check(box.low);
        check(box.high);
    });
    return box;
}

Distance distance(const Shape& a, const Shape& b) {
    if (bounds(a).empty() || bounds(b).empty()) return {};
    Search search;
    const auto contained = [&](const Shape& shape, const Shape& other) {
        if (const auto* area = std::get_if<Area>(&other)) {
            if (const auto* polygon = std::get_if<Area>(&shape)) {
                for (const auto& ring : polygon->rings()) {
                    if (area->contains(ring.front())) search.contact(xy(ring.front()));
                }
            } else {
                spines(shape, [&](const Spine& s) {
                    if (area->contains(s.a)) search.contact(xy(s.a));
                });
            }
        }
    };
    contained(a, b);
    contained(b, a);
    if (search.best.nm > 0) {
        spines(a, [&](const Spine& p) {
            if (search.best.nm > 0) spines(b, [&](const Spine& q) { search.pair(p, q); });
        });
    }
    return search.best;
}

void Neighbours::put(int key, Shape shape) {
    m_boxes.put(key, bounds(shape));
    m_shapes.insert_or_assign(key, std::move(shape));
}

void Neighbours::remove(int key) {
    m_boxes.remove(key);
    m_shapes.erase(key);
}

std::vector<int> Neighbours::about(const Bounds& box, Length limit) const {
    return box.empty() ? std::vector<int>() : m_boxes.meeting(expanded(box, limit));
}

std::vector<Neighbours::Hit> Neighbours::within(const Shape& shape, Length limit) const {
    std::vector<Hit> hits;
    const auto box = bounds(shape);
    if (box.empty()) return hits;
    for (int id : about(box, limit)) {
        const auto gap = distance(shape, m_shapes.at(id));
        if (gap.nm <= static_cast<double>(limit)) hits.push_back({id, gap});
    }
    std::ranges::sort(hits, [](const Hit& a, const Hit& b) {
        return a.gap.nm == b.gap.nm ? a.key < b.key : a.gap.nm < b.gap.nm;
    });
    return hits;
}

std::vector<Neighbours::Hit> Neighbours::within(Bounds box, Length limit) const {
    if (box.empty() || box.low.y > box.high.y) return {};
    if (box.low.x == box.high.x || box.low.y == box.high.y) return within(Line{box.low, box.high, 0}, limit);
    return within(Area::rectangle(box.low, box.high), limit);
}

} // namespace bl::planar
