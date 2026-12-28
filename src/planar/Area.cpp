#include "planar/Area.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

namespace bl::planar {
namespace {

void check(Point p) {
    if (p.x < -kLimit || p.x > kLimit || p.y < -kLimit || p.y > kLimit) {
        throw std::out_of_range("Keep the whole outline within 1,000 mm of the origin on each axis.");
    }
}

// Signed 128-bit arithmetic on both toolchains. The high limb never approaches its limit
// for the working square (ADR 0016). Only the low limb is allowed to wrap.
using U = std::uint64_t;
struct Wide {
    Length high = 0;
    U low = 0;
    auto operator<=>(const Wide&) const = default;
    Wide operator-() const { return {-high - (low != 0), U(0) - low}; }
    Wide operator+(Wide b) const { return {high + b.high + (low + b.low < low), low + b.low}; }
    Wide operator-(Wide b) const { return *this + -b; }
    int sign() const { return high < 0 ? -1 : (high || low ? 1 : 0); }
    double value() const {
        if (high < 0) {
            return -(-*this).value();
        }
        return static_cast<double>(high) * 0x1p64 + static_cast<double>(low);
    }
};

Wide product(Length x, Length y) {
    const U a = x < 0 ? -x : x, b = y < 0 ? -y : y;
    const U al = std::uint32_t(a), ah = a >> 32, bl = std::uint32_t(b), bh = b >> 32;
    const U bottom = al * bl;
    const U mid = (bottom >> 32) + al * bh + ah * bl;
    const Wide out{static_cast<Length>(ah * bh + (mid >> 32)), (mid << 32) | std::uint32_t(bottom)};
    return (x < 0) == (y < 0) ? out : -out;
}

Wide cross(Point a, Point b) { return product(a.x, b.y) - product(a.y, b.x); }

// The same between points of the working square: their differences are at most 2 * kLimit, so this fits 64 bits.
inline Length det(Point a, Point b) { return a.x * b.y - a.y * b.x; }
inline int side(Point a, Point b, Point p) {
    const Length d = det(b - a, p - a);
    return (d > 0) - (d < 0);
}

// The largest whole q with q * d <= n, for n >= 0 and q below 2^40. The floating-point guess is off by one at
// most and exact products settle it: every platform gets the same number.
Length quotient(Wide n, Length d) {
    auto q = static_cast<Length>(n.value() / static_cast<double>(d));
    while (product(q, d) > n) --q;
    while (product(q + 1, d) <= n) ++q;
    return q;
}

// To the nearest whole number, halves away from zero, so that mirrored shapes stay mirrored.
Length rounded(Wide n, Length d) {
    if (d < 0) {
        return rounded(-n, -d);
    }
    if (n.high < 0) {
        return -rounded(-n, d);
    }
    return quotient(n + Wide{0, static_cast<U>(d / 2)}, d);
}

// The grid cell a fraction lies in. A cell reaches from half a nanometre below its middle up to, and without,
// half a nanometre above, wherever it is: every place belongs to exactly one.
Length cell(Wide n, Length d) {
    if (d < 0) {
        return cell(-n, -d);
    }
    n = n + Wide{0, static_cast<U>(d / 2)};
    return n.high < 0 ? -quotient(-n + Wide{0, static_cast<U>(d - 1)}, d) : quotient(n, d);
}

struct Edge {
    Point a, b;
    int set;
};

template <class Visit> void edges(const Ring& ring, Visit visit) {
    if (ring.size() < 2) {
        return;
    }
    Point prev = ring.back();
    for (Point p : ring) {
        if (prev != p) {
            visit(prev, p);
        }
        prev = p;
    }
}

Wide twice(const Ring& ring) {
    Wide sum;
    edges(ring, [&](Point a, Point b) { sum = sum + cross(a, b); });
    return sum;
}

inline bool between(Point a, Point b, Point p) {
    return p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
           p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}

// Whether an edge runs through the grid cell of p. It touches a cell without entering it only at a corner, of which
// the lower left one belongs to the cell.
inline bool passes(const Edge& e, Point p) {
    if (!between(e.a, e.b, p)) {
        return false;
    }
    const Point v = e.b - e.a;
    const Length d = det(v, p - e.a), reach = std::abs(v.x) + std::abs(v.y);
    return std::abs(d) <= (reach - 1) / 2 ||
           (std::abs(d) <= reach && 2 * d == v.x - v.y && std::abs(v.x - v.y) == reach && p.x > std::min(e.a.x, e.b.x));
}

// The cell in which two edges cross inside both.
inline std::optional<Point> crossing(const Edge& e, const Edge& f) {
    if (side(e.a, e.b, f.a) * side(e.a, e.b, f.b) >= 0 || side(f.a, f.b, e.a) * side(f.a, f.b, e.b) >= 0) {
        return {};
    }
    const Point v = e.b - e.a, w = f.b - f.a;
    const Length denominator = det(v, w), numerator = det(f.a - e.a, w);
    return Point{cell(product(e.a.x, denominator) + product(v.x, numerator), denominator),
                 cell(product(e.a.y, denominator) + product(v.y, numerator), denominator)};
}

inline Length left(const Edge& e) { return std::min(e.a.x, e.b.x); }
inline Length right(const Edge& e) { return std::max(e.a.x, e.b.x); }
inline Length bottom(const Edge& e) { return std::min(e.a.y, e.b.y); }
inline Length top(const Edge& e) { return std::max(e.a.y, e.b.y); }

// Horizontal bands across everything: only what shares a band can meet.
struct Bands {
    Length low = 0, height = 1;
    size_t count = 1;
    Bands(Length lo, Length hi, size_t edges)
        : low(lo), count(std::clamp<size_t>(edges / 64, 1, 512)) {
        height = (hi - lo) / static_cast<Length>(count) + 1;
    }
    size_t of(Length y) const { return static_cast<size_t>((y - low) / height); }
};

// Cuts the edges wherever they cross or touch, so that they meet at shared ends only (ADR 0016). Crossings go to the
// middle of their grid cell, and so does every edge that runs through this cell. An edge bent like this also goes to
// the corners whose cells it runs through, and takes along whatever else runs through those. Bent edges then cannot
// cross anew, and there is nothing to repeat. Edges without crossings stay as they are.
void separate(std::vector<Edge>& edges) {
    struct Active {
        Length right, bottom, top;
        size_t edge;
    };
    struct Cut {
        size_t edge;
        Length along;
        Point at;
    };
    Length low = kLimit, high = -kLimit;
    for (const Edge& e : edges) {
        low = std::min(low, bottom(e));
        high = std::max(high, top(e));
    }
    const Bands bands(low, high, edges.size());
    std::vector<std::pair<Length, size_t>> order;
    order.reserve(edges.size());
    for (size_t i = 0; i < edges.size(); ++i) order.emplace_back(left(edges[i]), i);
    std::ranges::sort(order);
    std::vector<Cut> cuts;
    const auto cut = [&](size_t i, Point p) {
        const Edge& e = edges[i];
        if (p != e.a && p != e.b) {
            const Point v = e.b - e.a, u = p - e.a;
            cuts.push_back({i, v.x * u.x + v.y * u.y, p});
        }
    };
    std::vector<std::pair<size_t, Point>> found; // crossings, by band
    std::vector<std::pair<size_t, Point>> close; // edges that run past a corner, but through its cell
    const auto compare = [&](size_t i, Point p) {
        const Edge& e = edges[i];
        if (p == e.a || p == e.b || !passes(e, p)) {
            return;
        }
        if (side(e.a, e.b, p)) {
            close.emplace_back(i, p);
        } else {
            cut(i, p);
        }
    };
    std::vector<std::vector<Active>> active(bands.count);
    for (const auto& [start, i] : order) {
        const Edge& e = edges[i];
        const Active entry{right(e), bottom(e), top(e), i};
        for (size_t band = bands.of(entry.bottom), last = bands.of(entry.top); band <= last; ++band) {
            auto& list = active[band];
            size_t count = 0;
            for (const Active& other : list) {
                if (other.right < start) {
                    continue;
                }
                list[count++] = other;
                if (other.top < entry.bottom || other.bottom > entry.top) {
                    continue;
                }
                const Edge& f = edges[other.edge];
                compare(i, f.a);
                compare(i, f.b);
                compare(other.edge, e.a);
                compare(other.edge, e.b);
                if (const auto p = crossing(e, f)) {
                    found.emplace_back(bands.of(p->y), *p);
                }
            }
            list.resize(count);
            list.push_back(entry);
        }
    }
    std::ranges::sort(found);
    found.erase(std::ranges::unique(found).begin(), found.end());
    std::vector<size_t> open; // bent edges
    std::vector<char> bent(edges.size());
    const auto bend = [&](size_t i) {
        if (!bent[i]) {
            bent[i] = true;
            open.push_back(i);
        }
    };
    if (!found.empty()) {
        std::vector<std::ptrdiff_t> first(bands.count + 1);
        for (const auto& [band, p] : found) ++first[band + 1];
        for (size_t band = 0; band < bands.count; ++band) first[band + 1] += first[band];
        for (size_t i = 0; i < edges.size(); ++i) {
            const Edge& e = edges[i];
            for (size_t band = bands.of(bottom(e)), last = bands.of(top(e)); band <= last; ++band) {
                const auto end = found.begin() + first[band + 1];
                auto it = std::lower_bound(found.begin() + first[band], end, left(e),
                                           [](const auto& crossed, Length x) { return crossed.second.x < x; });
                for (; it != end && it->second.x <= right(e); ++it) {
                    if (passes(e, it->second)) {
                        bend(i);
                        cut(i, it->second);
                    }
                }
            }
        }
    }
    if (!open.empty() && !close.empty()) {
        std::ranges::sort(close);
        close.erase(std::ranges::unique(close).begin(), close.end());
        std::vector<std::pair<Point, size_t>> by;
        for (const auto& [edge, p] : close) by.emplace_back(p, edge);
        std::ranges::sort(by);
        std::vector<char> reached(by.size());
        while (!open.empty()) {
            const size_t i = open.back();
            open.pop_back();
            for (auto it = std::ranges::lower_bound(close, i, {}, [](const auto& c) { return c.first; });
                 it != close.end() && it->first == i; ++it) {
                cut(i, it->second);
                auto k = static_cast<size_t>(std::ranges::lower_bound(by, std::pair(it->second, size_t(0))) - by.begin());
                for (; k < by.size() && by[k].first == it->second && !reached[k]; ++k) {
                    reached[k] = true;
                    bend(by[k].second);
                }
            }
        }
    }
    std::ranges::sort(cuts, {}, [](const Cut& c) { return std::pair(c.edge, c.along); });
    for (size_t k = 0; k < cuts.size();) {
        const size_t i = cuts[k].edge;
        const Edge e = edges[i];
        Point from = e.a;
        for (; k < cuts.size() && cuts[k].edge == i; ++k) {
            if (cuts[k].at != from) {
                edges.push_back({from, cuts[k].at, e.set});
                from = cuts[k].at;
            }
        }
        edges[i].a = from;
    }
}

// Direction order from the positive X axis, without angles.
inline bool before(Point a, Point b) {
    const auto lower = [](Point p) { return p.y < 0 || (p.y == 0 && p.x < 0); };
    return lower(a) != lower(b) ? !lower(a) : det(a, b) > 0;
}

// An edge of the result, with material on its left, between numbered corners.
struct Side {
    Point a, b;
    size_t from, to;
};

// The edges once each, and how often each set runs along them. What runs back and forth equally often is gone, so
// every corner has as many ways in as out, and what hangs together contains loops.
struct Span {
    Point a, b;
    std::array<int, 2> weight{};
};

template <class Inside> std::vector<Side> boundary(const std::vector<Edge>& input, size_t& corners, Inside inside) {
    std::vector<Span> spans;
    spans.reserve(input.size());
    for (const Edge& e : input) {
        const bool along = e.a < e.b;
        Span s{along ? e.a : e.b, along ? e.b : e.a};
        s.weight[e.set] = along ? 1 : -1;
        spans.push_back(s);
    }
    std::ranges::sort(spans, {}, [](const Span& s) { return std::pair(s.a, s.b); });
    size_t count = 0;
    for (size_t i = 0; i < spans.size();) {
        Span s = spans[i++];
        for (; i < spans.size() && spans[i].a == s.a && spans[i].b == s.b; ++i) {
            for (int set : {0, 1}) s.weight[set] += spans[i].weight[set];
        }
        if (s.weight[0] || s.weight[1]) {
            spans[count++] = s;
        }
    }
    spans.resize(count);

    // The corners, and the spans that meet in each.
    struct End {
        Point at;
        size_t span;
        bool far;
    };
    std::vector<End> ends;
    ends.reserve(2 * count);
    for (const bool far : {false, true}) {
        for (size_t i = 0; i < count; ++i) {
            ends.push_back({far ? spans[i].b : spans[i].a, i, far});
        }
    }
    const auto middle = ends.begin() + static_cast<std::ptrdiff_t>(count);
    std::ranges::sort(middle, ends.end(), {}, &End::at); // the near ends are in order already
    std::ranges::inplace_merge(ends, middle, {}, &End::at);
    std::vector<std::array<size_t, 2>> corner(count);
    std::vector<size_t> first;
    for (size_t i = 0; i < ends.size(); ++i) {
        if (i == 0 || ends[i].at != ends[i - 1].at) {
            first.push_back(i);
        }
        corner[ends[i].span][ends[i].far] = first.size() - 1;
    }
    corners = first.size();
    first.push_back(ends.size());

    // A ray from the middle of a span, along +X, gives the winding on that side of it. Everything that hangs
    // together with it follows from there, corner by corner: one ray for each separate piece.
    using Winding = std::array<int, 2>;
    Length low = kLimit, high = -kLimit;
    for (const Span& s : spans) {
        low = std::min({low, s.a.y, s.b.y});
        high = std::max({high, s.a.y, s.b.y});
    }
    const Bands bands(low, high, count);
    std::vector<std::vector<size_t>> inBand(bands.count);
    for (auto& band : inBand) band.reserve(2 * count / bands.count);
    for (size_t i = 0; i < count; ++i) {
        const auto [a, b] = std::minmax(spans[i].a.y, spans[i].b.y);
        for (size_t band = bands.of(a), last = bands.of(b); a != b && band <= last; ++band) {
            inBand[band].push_back(i);
        }
    }
    const auto beside = [&](size_t query) {
        const Point twiceMiddle = spans[query].a + spans[query].b;
        Winding winding{};
        for (const size_t i : inBand[bands.of(low + (twiceMiddle.y - 2 * low) / 2)]) {
            const Span& s = spans[i];
            const bool up = 2 * s.a.y <= twiceMiddle.y;
            if (i == query || up == (2 * s.b.y <= twiceMiddle.y) || 2 * std::max(s.a.x, s.b.x) < twiceMiddle.x) {
                continue;
            }
            const int sense = up ? 1 : -1;
            if (cross(s.b - s.a, twiceMiddle - s.a - s.a).sign() == sense) {
                for (int set : {0, 1}) winding[set] += sense * s.weight[set];
            }
        }
        return winding;
    };
    std::vector<Winding> onRight(count); // on the left it is more by the weight
    const auto shifted = [&](Winding w, size_t span, int sign) {
        for (int set : {0, 1}) w[set] += sign * spans[span].weight[set];
        return w;
    };
    std::vector<char> known(count), done(corners);
    std::vector<size_t> open;
    for (size_t seed = 0; seed < count; ++seed) {
        if (known[seed] || spans[seed].a.y == spans[seed].b.y) {
            continue; // a level span hangs together with a sloping one
        }
        const Winding found = beside(seed);
        onRight[seed] = spans[seed].a.y < spans[seed].b.y ? found : shifted(found, seed, -1);
        known[seed] = true;
        open.push_back(seed);
        while (!open.empty()) {
            const size_t span = open.back();
            open.pop_back();
            for (const size_t c : corner[span]) {
                if (done[c]) {
                    continue;
                }
                done[c] = true;
                const std::span spokes(ends.data() + first[c], first[c + 1] - first[c]);
                const auto away = [&](const End& e) {
                    return e.far ? spans[e.span].a - spans[e.span].b : spans[e.span].b - spans[e.span].a;
                };
                if (spokes.size() > 2) {
                    std::ranges::sort(spokes, before, away);
                }
                size_t k = 0;
                while (spokes[k].span != span) ++k;
                // Counterclockwise round the corner, from the sector after this span to the one before it.
                Winding sector = spokes[k].far ? onRight[span] : shifted(onRight[span], span, 1);
                for (size_t step = 1; step < spokes.size(); ++step) {
                    const End& next = spokes[(k + step) % spokes.size()];
                    const Winding other = shifted(sector, next.span, next.far ? -1 : 1);
                    if (!known[next.span]) {
                        known[next.span] = true;
                        onRight[next.span] = next.far ? other : sector;
                        open.push_back(next.span);
                    }
                    sector = other;
                }
            }
        }
    }
    std::vector<Side> result;
    result.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const Winding r = onRight[i], l = shifted(r, i, 1);
        const bool inLeft = inside(l[0], l[1]), inRight = inside(r[0], r[1]);
        if (inLeft != inRight) {
            const Span& s = spans[i];
            result.push_back(inLeft ? Side{s.a, s.b, corner[i][0], corner[i][1]} : Side{s.b, s.a, corner[i][1], corner[i][0]});
        }
    }
    return result;
}

void canonical(const Ring& ring, std::vector<Ring>& out) {
    Ring simple;
    for (size_t i = 0; i < ring.size(); ++i) {
        if (side(ring[(i + ring.size() - 1) % ring.size()], ring[i], ring[(i + 1) % ring.size()])) {
            simple.push_back(ring[i]);
        }
    }
    if (simple.size() >= 3 && twice(simple).sign()) {
        std::rotate(simple.begin(), std::min_element(simple.begin(), simple.end()), simple.end());
        out.push_back(std::move(simple));
    }
}

std::vector<Ring> trace(const std::vector<Side>& sides, size_t corners) {
    // The sides are already split. At a touching corner continue immediately clockwise
    // from the reverse incoming direction to keep the same face on the left.
    std::vector<size_t> first(corners + 1), leaving(sides.size());
    for (const Side& s : sides) ++first[s.from + 1];
    for (size_t c = 0; c < corners; ++c) first[c + 1] += first[c];
    std::vector<size_t> filled(first.begin(), first.end() - 1);
    for (size_t i = 0; i < sides.size(); ++i) leaving[filled[sides[i].from]++] = i;

    constexpr size_t nowhere = std::numeric_limits<size_t>::max();
    std::vector<size_t> place(corners, nowhere); // of a corner in the path
    std::vector<char> used(sides.size());
    std::vector<Ring> result;
    std::vector<size_t> path;
    for (size_t start = 0; start < sides.size(); ++start) {
        if (used[start]) continue;
        path.clear();
        size_t current = start;
        do {
            if (used[current]) {
                throw std::domain_error("The outline cannot be separated on the nanometre grid.");
            }
            used[current] = true;
            const Side& e = sides[current];
            place[e.from] = path.size();
            path.push_back(current);
            if (const size_t back = place[e.to]; back != nowhere) {
                Ring ring;
                for (size_t i = back; i < path.size(); ++i) {
                    ring.push_back(sides[path[i]].a);
                    place[sides[path[i]].from] = nowhere;
                }
                canonical(ring, result);
                path.resize(back);
            }
            const Point back = e.a - e.b;
            if (first[e.to] == first[e.to + 1]) {
                throw std::domain_error("The outline cannot be separated on the nanometre grid.");
            }
            current = leaving[first[e.to]];
            for (size_t i = first[e.to] + 1; i < first[e.to + 1]; ++i) {
                const Point candidate = sides[leaving[i]].b - e.b, best = sides[current].b - e.b;
                if (before(candidate, back) != before(best, back) ? before(candidate, back) : before(best, candidate)) {
                    current = leaving[i];
                }
            }
        } while (current != start);
    }
    std::ranges::sort(result);
    return result;
}

double separation(Point p, Point a, Point b) {
    const auto u = p - a, v = b - a;
    const auto dot = [](Point a, Point b) { return a.x * b.x + a.y * b.y; };
    const auto norm = [](Point a) { return std::sqrt(static_cast<double>(a.x * a.x + a.y * a.y)); };
    if (dot(u, v) <= 0) return norm(u);
    if (dot(p - b, v) >= 0) return norm(p - b);
    return std::abs(cross(v, u).value()) / norm(v);
}

} // namespace

bool Bounds::contains(Point p) const { return between(low, high, p) && !empty(); }

void Bounds::add(Point p) {
    low.x = std::min(low.x, p.x);
    low.y = std::min(low.y, p.y);
    high.x = std::max(high.x, p.x);
    high.y = std::max(high.y, p.y);
}

Area Area::combine(std::span<const Ring> first, std::span<const Ring> second, Op op) {
    std::vector<Edge> segments;
    const auto add = [&](std::span<const Ring> rings, int set) {
        for (const auto& ring : rings) {
            for (auto p : ring) check(p);
            edges(ring, [&](Point a, Point b) { segments.push_back({a, b, set}); });
        }
    };
    add(first, 0);
    add(second, 1);
    if (segments.empty()) return {};
    separate(segments);
    const auto inside = [op](int a, int b) {
        switch (op) {
        case Op::EvenOdd: return a % 2 != 0;
        case Op::Union: return a != 0 || b != 0;
        case Op::Subtract: return a != 0 && b == 0;
        case Op::Intersection: return a != 0 && b != 0;
        case Op::Xor: return (a != 0) != (b != 0);
        case Op::Positive: return a > 0;
        }
        return false;
    };
    Area area;
    size_t corners = 0;
    const auto sides = boundary(segments, corners, inside);
    area.m_rings = trace(sides, corners);
    return area;
}

Area::Area(Ring ring) : Area(clean(std::span(&ring, 1))) {}
Area Area::clean(std::span<const Ring> rings) { return combine(rings, {}, Op::EvenOdd); }
Area Area::joined(const Area& other) const { return combine(m_rings, other.m_rings, Op::Union); }
Area Area::subtract(const Area& other) const { return combine(m_rings, other.m_rings, Op::Subtract); }
Area Area::subtract(std::span<const Area> others) const {
    std::vector<Ring> rings;
    for (const Area& other : others) rings.insert(rings.end(), other.m_rings.begin(), other.m_rings.end());
    return combine(m_rings, rings, Op::Subtract);
}
Area Area::intersect(const Area& other) const { return combine(m_rings, other.m_rings, Op::Intersection); }
Area Area::exclusiveOr(const Area& other) const { return combine(m_rings, other.m_rings, Op::Xor); }

Area Area::join(std::span<const Area> areas) {
    // Disjoint groups can be traced independently. A board may hold thousands of
    // unrelated tracks whose edges should never enter the same winding query.
    std::vector<Bounds> boxes;
    std::vector<size_t> order, parent;
    for (const auto& area : areas) {
        if (!area.empty()) order.push_back(boxes.size());
        parent.push_back(boxes.size());
        boxes.push_back(area.bounds());
    }
    const auto root = [&](size_t i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    std::ranges::sort(order, {}, [&](size_t i) { return boxes[i].low.x; });
    std::vector<size_t> active;
    for (const auto i : order) {
        const auto& current = boxes[i];
        std::erase_if(active, [&](size_t j) { return boxes[j].high.x < current.low.x; });
        for (auto j : active) {
            if (boxes[j].high.y >= current.low.y && current.high.y >= boxes[j].low.y) {
                parent[root(j)] = root(i);
            }
        }
        active.push_back(i);
    }
    std::map<size_t, std::vector<size_t>> groups;
    for (auto i : order) groups[root(i)].push_back(i);
    Area result;
    for (const auto& [key, ids] : groups) {
        std::vector<Ring> rings;
        for (auto i : ids) {
            const auto& src = areas[i].m_rings;
            rings.insert(rings.end(), src.begin(), src.end());
        }
        if (ids.size() > 1) rings = combine(rings, {}, Op::Union).m_rings;
        for (auto& ring : rings) result.m_rings.push_back(std::move(ring));
    }
    std::sort(result.m_rings.begin(), result.m_rings.end());
    return result;
}

double Area::area() const {
    Wide sum;
    for (const auto& ring : m_rings) sum = sum + twice(ring);
    return sum.value() * 0.5;
}

Bounds Area::bounds() const {
    Bounds result;
    for (const auto& ring : m_rings) {
        for (auto p : ring) result.add(p);
    }
    return result;
}

bool Area::contains(Point p) const {
    check(p);
    bool inside = false, border = false;
    for (const auto& ring : m_rings) {
        edges(ring, [&](Point a, Point b) {
            const int sign = side(a, b, p);
            if (!sign && between(a, b, p)) border = true;
            if ((a.y <= p.y) != (b.y <= p.y) && sign == (b.y > a.y ? 1 : -1)) inside = !inside;
        });
    }
    return inside || border;
}

double Area::distance(const Area& other) const {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& a : m_rings) {
        if (other.contains(a.front())) return 0;
    }
    for (const auto& b : other.m_rings) {
        if (contains(b.front())) return 0;
        for (const auto& a : m_rings) {
            edges(a, [&](Point p, Point q) {
                edges(b, [&](Point r, Point s) {
                    if (best == 0) return;
                    if (crossing({p, q, 0}, {r, s, 0})) best = 0;
                    best = std::min({best, separation(p, r, s), separation(q, r, s),
                                     separation(r, p, q), separation(s, p, q)});
                });
            });
        }
    }
    return best;
}

namespace {

constexpr Length scale = 1'000'000'000;
constexpr Point east{scale, 0}, north{0, scale}, west{-scale, 0}, south{0, -scale};

Length dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
Point turn(Point p) { return {-p.y, p.x}; }

// Both parts rounded towards zero. Comparing squared lengths settles the floating-point guess.
Point unit(Point v) {
    const Length squared = dot(v, v);
    if (!squared) throw std::invalid_argument("A direction needs two different points.");
    if (!v.x) return v.y > 0 ? north : south;
    if (!v.y) return v.x > 0 ? east : west;
    const double length = std::sqrt(static_cast<double>(squared));
    const auto component = [&](Length n) {
        const auto target = product(n * n, scale * scale);
        auto c = static_cast<Length>(std::abs(static_cast<double>(n)) / length * static_cast<double>(scale));
        while (product(c * c, squared) > target) --c;
        while (product((c + 1) * (c + 1), squared) <= target) ++c;
        return n < 0 ? -c : c;
    };
    return {component(v.x), component(v.y)};
}

// v is at most `scale` long and a radius at most 2 * kLimit, so the products fit 64 bits.
Point scaled(Point v, Length radius) {
    const auto part = [radius](Length n) {
        const Length size = (std::abs(n) * radius + scale / 2) / scale;
        return n < 0 ? -size : size;
    };
    return {part(v.x), part(v.y)};
}

Length magnitude(Point v) {
    const auto n = dot(v, v);
    auto root = static_cast<Length>(std::sqrt(static_cast<double>(n)));
    while (root * root > n) --root;
    while ((root + 1) * (root + 1) <= n) ++root;
    return root + (n - root * root > root); // to the nearest
}

void radiusCheck(Length r) {
    if (r <= 0 || r > 2 * kLimit) throw std::invalid_argument("Choose a positive radius within the board.");
}

void append(Ring& ring, Point p) {
    check(p);
    if (ring.empty() || p != ring.back()) ring.push_back(p);
}

Point tangent(Point a, Point b, Length radius) {
    const auto divisor = scale * scale + dot(a, b);
    const auto bisector = a + b;
    return {rounded(product(bisector.x, radius * scale), divisor),
            rounded(product(bisector.y, radius * scale), divisor)};
}

// Subdivide at most a quarter turn. A chord of length c has sagitta at most h
// when c² <= 4h(2r - h). A little under the 500 nm promised leaves room for rounding both endpoints.
void quarter(Ring& ring, Point centre, Length radius, Point a, Point b) {
    const auto chord = scaled(b, radius) - scaled(a, radius);
    const Length h = std::min<Length>(490, radius);
    if (dot(chord, chord) > 4 * h * (2 * radius - h)) {
        const auto mid = unit(a + b);
        quarter(ring, centre, radius, a, mid);
        quarter(ring, centre, radius, mid, b);
    } else {
        append(ring, centre + scaled(b, radius));
    }
}

void sweep(Ring& ring, Point centre, Length radius, Point a, Point b) {
    append(ring, centre + scaled(a, radius));
    while (cross(a, b).sign() < 0 || dot(a, b) < 0) {
        quarter(ring, centre, radius, a, turn(a));
        a = turn(a);
    }
    quarter(ring, centre, radius, a, b);
}

} // namespace

Area Area::rectangle(Point low, Point high, Length radius) {
    check(low);
    check(high);
    const auto size = high - low;
    if (size.x <= 0 || size.y <= 0 || radius < 0 || radius > std::min(size.x, size.y) / 2) {
        throw std::invalid_argument("Check the rectangle corners and corner radius.");
    }
    Area result;
    if (!radius) {
        result.m_rings.push_back({low, {high.x, low.y}, high, {low.x, high.y}});
    } else {
        Ring ring;
        sweep(ring, {low.x + radius, low.y + radius}, radius, west, south);
        sweep(ring, {high.x - radius, low.y + radius}, radius, south, east);
        sweep(ring, {high.x - radius, high.y - radius}, radius, east, north);
        sweep(ring, {low.x + radius, high.y - radius}, radius, north, west);
        if (ring.front() == ring.back()) ring.pop_back();
        canonical(std::move(ring), result.m_rings);
    }
    return result;
}

Area Area::circle(Point centre, Length radius) {
    check(centre);
    radiusCheck(radius);
    const Point extent{radius, radius};
    return rectangle(centre - extent, centre + extent, radius);
}

Area Area::track(Point start, Point end, Length halfWidth) {
    check(start);
    check(end);
    radiusCheck(halfWidth);
    if (start == end) return circle(start, halfWidth);
    const auto normal = turn(unit(end - start));
    const auto opposite = Point{} - normal;
    Ring ring;
    sweep(ring, start, halfWidth, normal, opposite);
    sweep(ring, end, halfWidth, opposite, normal);
    return Area(std::move(ring));
}

Area Area::arcTrack(Point centre, Point start, Point end, bool clockwise, Length halfWidth) {
    check(centre);
    check(start);
    check(end);
    radiusCheck(halfWidth);
    if (clockwise) std::swap(start, end);
    const auto radius = magnitude(start - centre);
    if (!radius || std::abs(radius - magnitude(end - centre)) > 1) {
        throw std::invalid_argument("Choose both ends on the same circle.");
    }
    const auto outer = radius + halfWidth, inner = radius - halfWidth;
    radiusCheck(outer);
    // Directions within a few nanometres can coincide after normalisation.
    // Keep the original sense so a nearly complete turn cannot become a short arc.
    const auto a = unit(start - centre);
    auto b = unit(end - centre);
    const int sense = side(centre, start, end);
    if (start == end || (sense < 0 && dot(a, b) > 0 && cross(a, b).sign() >= 0)) {
        auto disk = circle(centre, outer);
        return inner > 0 ? disk.subtract(circle(centre, inner)) : disk;
    }
    if (sense >= 0 && dot(a, b) > 0 && cross(a, b).sign() < 0) b = a;
    Ring ring;
    sweep(ring, centre, outer, a, b);
    if (inner > 0) {
        Ring rim;
        sweep(rim, centre, inner, a, b);
        ring.insert(ring.end(), rim.rbegin(), rim.rend());
    } else {
        ring.push_back(centre);
    }
    return join(std::array{Area(std::move(ring)), circle(start, halfWidth), circle(end, halfWidth)});
}

Area Area::offset(Length distance, Corner corner) const {
    if (distance == 0 || empty()) return *this;
    if (distance < -2 * kLimit || distance > 2 * kLimit) {
        throw std::out_of_range("Offset is outside the working square.");
    }
    const auto radius = std::abs(distance);
    if (const Bounds box = bounds(); distance < 0 && std::min(box.high.x - box.low.x, box.high.y - box.low.y) <= 2 * radius) {
        return {};
    }
    // Use the very same polygon for dilation and erosion. A separate arc
    // starting at each edge normal would put the chords in different places.
    Ring disk, directions;
    if (corner == Corner::Round) {
        disk = circle({}, radius).rings().front();
        std::rotate(disk.begin(), std::max_element(disk.begin(), disk.end()), disk.end());
        for (size_t i = 0; i < disk.size(); ++i) {
            directions.push_back(turn(disk[i] - disk[(i + 1) % disk.size()]));
        }
    }
    // Every edge moves out by the distance, and the outline goes on to the next one round the corner or, on the inner
    // side of a corner, back through it. The result is where this path winds round more than zero times.
    std::vector<Ring> paths;
    for (const auto& ring : m_rings) {
        const size_t n = ring.size();
        std::vector<Point> normals, shifts;
        std::vector<size_t> support;
        edges(ring, [&](Point a, Point b) { // edge i leads to corner i
            const auto normal = turn(distance > 0 ? a - b : b - a);
            normals.push_back(normal);
            if (corner == Corner::Round) {
                // The first disk edge whose outward normal reaches this direction
                // starts at the vertex furthest along the normal.
                const auto it = std::lower_bound(directions.begin(), directions.end(), normal, before);
                support.push_back(it == directions.end() ? 0 : it - directions.begin());
                shifts.push_back(disk[support.back()]);
            } else {
                shifts.push_back(scaled(unit(normal), radius));
            }
        });
        // On the inner side of a corner the path may go straight across instead of through the corner, when the strips
        // that both edges sweep over cover the triangle this cuts off. Finely divided arcs need no spokes then.
        const auto covers = [&](size_t edge, Point along, Point other) {
            const Length strip = det(shifts[edge], along), back = det(shifts[edge], other), up = det(other, along);
            return std::abs(back) <= std::abs(strip) && (up == 0 || (up > 0) == (strip > 0));
        };
        Ring path;
        for (size_t i = 0; i < n; ++i) {
            const size_t next = (i + 1) % n;
            const Point centre = ring[i];
            append(path, centre + shifts[i]);
            const Length turning = det(normals[i], normals[next]);
            if (distance > 0 ? turning <= 0 : turning >= 0) {
                if (!covers(i, centre - ring[(i + n - 1) % n], shifts[next]) || !covers(next, ring[next] - centre, shifts[i])) {
                    append(path, centre);
                }
            } else if (corner == Corner::Round) {
                const size_t step = distance > 0 ? 1 : disk.size() - 1;
                for (auto k = support[i]; k != support[next]; k = (k + step) % disk.size()) {
                    append(path, centre + disk[k]);
                }
            } else if (corner == Corner::Square) {
                const auto a = unit(normals[i]), b = unit(normals[next]);
                // Limit mitres to four radii so a nearly reversed corner cannot form a long spike.
                if (scale * scale + dot(a, b) >= scale * scale / 8) {
                    append(path, centre + tangent(a, b, radius));
                }
            }
            append(path, centre + shifts[next]);
        }
        paths.push_back(std::move(path));
    }
    return combine(paths, {}, Op::Positive);
}

} // namespace bl::planar
