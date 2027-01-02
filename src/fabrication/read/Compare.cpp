#include "fabrication/read/Compare.h"

#include "fabrication/read/Parsing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace bl::fabrication::read {
namespace {

using planar::Bounds;
using planar::Pieces;
using planar::Ring;

double lengthOf(Point v) { return std::hypot(static_cast<double>(v.x), static_cast<double>(v.y)); }
bool isNear(Point a, Point b, Length reach) { return lengthOf(b - a) <= static_cast<double>(reach); }
Point middleOf(Point a, Point b) { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

Bounds round(Point p, Length reach) {
    Bounds box;
    box.add(p - Point{reach, reach});
    box.add(p + Point{reach, reach});
    return box;
}

Point laid(Point p, const Lie& lie) {
    if (lie.mirrored) {
        p.x = -p.x;
    }
    for (int i = 0; i < lie.quarters; ++i) {
        p = {-p.y, p.x};
    }
    return p + lie.by;
}

// All ways a picture can lie, the likely ones first.
std::array<Lie, 8> lies() { return {{{}, {true, 0}, {false, 2}, {true, 2}, {false, 1}, {false, 3}, {true, 1}, {true, 3}}}; }

Bounds laid(const Bounds& box, const Lie& lie) {
    Bounds out;
    out.add(laid(box.low, lie));
    out.add(laid(box.high, lie));
    return out;
}

// --- areas ---------------------------------------------------------------------------------------------

Area shrunk(const Area& area, Length by) { return area.empty() || by <= 0 ? area : area.offset(-by); }

void measure(Patch& patch, Length same) {
    const Bounds box = patch.area.bounds();
    std::size_t points = 0;
    for (const Ring& ring : patch.area.rings()) {
        points += ring.size();
    }
    Area deepest = patch.area;
    Length low = 0, high = std::min(box.high.x - box.low.x, box.high.y - box.low.y) / 2 + 1;
    for (int step = points > 3000 ? 5 : 16; step > 0 && high - low > 250; --step) { // a whole layer need not be measured that well
        const Length middle = (low + high) / 2;
        if (Area inner = patch.area.offset(-middle); inner.empty()) {
            high = middle;
        } else {
            low = middle;
            deepest = std::move(inner);
        }
    }
    patch.width = 2 * low + same;
    patch.at = insideOf(deepest);
}

// Places just inside the edge of an area, from all over it.
std::vector<Point> samplesOf(const Area& area) {
    constexpr std::size_t kMost = 64;
    constexpr double kInside = 3'000.0;
    std::vector<Point> out;
    const auto& rings = area.rings();
    const std::size_t step = std::max<std::size_t>(1, rings.size() / kMost);
    for (std::size_t i = 0; i < rings.size(); i += step) {
        const Ring& ring = rings[i];
        Point a, b;
        double longest = 0.0;
        for (std::size_t k = 0; k < ring.size(); ++k) {
            const Point from = ring[k], to = ring[(k + 1) % ring.size()];
            if (const double length = lengthOf(to - from); length > longest) {
                longest = length, a = from, b = to;
            }
        }
        if (longest > 0.0) { // the area is on its left
            const Point p = middleOf(a, b) + Point{std::llround(-static_cast<double>(b.y - a.y) * kInside / longest),
                                                   std::llround(static_cast<double>(b.x - a.x) * kInside / longest)};
            if (area.contains(p)) {
                out.push_back(p);
            }
        }
    }
    return out;
}

// --- holes ---------------------------------------------------------------------------------------------

Bore ordered(Bore b) { // which end of a slot comes first does not matter
    if (std::pair(b.to.x, b.to.y) < std::pair(b.from.x, b.from.y)) {
        std::swap(b.from, b.to);
    }
    return b;
}
double apart(const Bore& a, const Bore& b) { // of slots either way round, as nearly upright ones may swap their ends
    return std::min(std::max(lengthOf(b.from - a.from), lengthOf(b.to - a.to)), std::max(lengthOf(b.to - a.from), lengthOf(b.from - a.to)));
}

} // namespace

Point insideOf(const Area& area) {
    if (area.empty()) {
        return {};
    }
    const Bounds box = area.bounds();
    Point best = area.rings().front().front();
    double widest = -1.0;
    std::vector<double> crossings;
    for (const double share : {0.5, 0.25, 0.75, 0.1, 0.9}) {
        const double y = std::floor(static_cast<double>(box.low.y) + share * static_cast<double>(box.high.y - box.low.y)) + 0.5;
        crossings.clear();
        for (const Ring& ring : area.rings()) {
            Point a = ring.back();
            for (const Point b : ring) {
                if ((static_cast<double>(a.y) > y) != (static_cast<double>(b.y) > y)) {
                    crossings.push_back(static_cast<double>(a.x) + (y - static_cast<double>(a.y)) * static_cast<double>(b.x - a.x) / static_cast<double>(b.y - a.y));
                }
                a = b;
            }
        }
        std::ranges::sort(crossings);
        for (std::size_t i = 0; i + 1 < crossings.size(); i += 2) {
            if (const double width = crossings[i + 1] - crossings[i]; width > widest * 1.5) { // the middle line is as good as another
                widest = width;
                best = {std::llround((crossings[i] + crossings[i + 1]) / 2), std::llround(y - 0.5)};
            }
        }
    }
    return best;
}

Patches patchesBetween(const Area& wanted, const Area& made, Length same, std::size_t most) {
    struct Found {
        double size;
        bool missing;
        std::size_t piece;
    };
    const std::array<Pieces, 2> sides{Pieces(shrunk(made.subtract(wanted), same / 2)), Pieces(shrunk(wanted.subtract(made), same / 2))};
    std::vector<Found> found;
    for (const bool missing : {true, false}) {
        const auto& pieces = sides[missing].all();
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            found.push_back({pieces[i].size, missing, i});
        }
    }
    std::ranges::stable_sort(found, std::greater(), &Found::size);
    Patches out;
    out.count = static_cast<int>(found.size());
    for (const Found& f : found) {
        if (out.all.size() == most) {
            break;
        }
        const Pieces& side = sides[f.missing];
        std::vector<Ring> rings;
        for (const int ring : side.all()[f.piece].rings) {
            rings.push_back(side.area().rings()[static_cast<std::size_t>(ring)]);
        }
        Patch& patch = out.all.emplace_back(Patch{.missing = f.missing, .area = Area::clean(rings)});
        measure(patch, same);
    }
    return out;
}

bool isSame(const Area& wanted, const Area& made, Length same) {
    return wanted == made || (shrunk(wanted.subtract(made), same / 2).empty() && shrunk(made.subtract(wanted), same / 2).empty());
}

std::optional<Lie> lieOf(const Area& wanted, const Area& made, Length same) {
    if (wanted.empty() || made.empty() || std::abs(wanted.area() - made.area()) > 0.03 * std::max(wanted.area(), made.area())) {
        return std::nullopt;
    }
    const Bounds from = wanted.bounds(), to = made.bounds();
    const std::vector<Point> samples = samplesOf(wanted);
    for (Lie lie : lies()) {
        const Bounds box = laid(from, lie);
        lie.by = to.low - box.low;
        if (!isNear(box.high + lie.by, to.high, same)) {
            continue;
        }
        // Most are ruled out by a few places. The rest is compared in full.
        const auto misses = std::ranges::count_if(samples, [&](Point p) { return !made.contains(laid(p, lie)); });
        if (misses * 10 > std::ssize(samples)) {
            continue;
        }
        std::vector<Ring> rings = wanted.rings();
        for (Ring& ring : rings) {
            for (Point& p : ring) {
                p = laid(p, lie);
            }
        }
        if (isSame(Area::clean(rings), made, 2 * same)) { // the corner it was moved by is that little off as well
            if (!lie.mirrored && lie.quarters == 0 && isNear(lie.by, {}, same)) {
                lie.by = {};
            }
            return lie;
        }
    }
    return std::nullopt;
}

std::vector<BoreFault> boreFaults(std::span<const Bore> wanted, std::span<const Bore> made, Length same) {
    using Kind = BoreFault::Kind;
    planar::BoxIndex where;
    for (std::size_t i = 0; i < made.size(); ++i) {
        where.put(static_cast<int>(i), round(middleOf(made[i].from, made[i].to), 0));
    }
    std::vector<BoreFault> out;
    std::vector<char> taken(made.size());
    std::vector<int> left;
    const auto isAlike = [&](const Bore& a, const Bore& b) { return a.plated == b.plated && std::abs(a.size - b.size) <= same / 2; };
    for (int i = 0; i < static_cast<int>(wanted.size()); ++i) {
        const Bore& w = wanted[static_cast<std::size_t>(i)];
        int best = -1;
        for (const int k : where.meeting(round(middleOf(w.from, w.to), same))) {
            const Bore& m = made[static_cast<std::size_t>(k)];
            if (!taken[static_cast<std::size_t>(k)] && apart(w, m) <= static_cast<double>(same) && (best < 0 || isAlike(w, m))) {
                best = k;
            }
        }
        if (best < 0) {
            left.push_back(i);
            continue;
        }
        taken[static_cast<std::size_t>(best)] = 1;
        const Bore& m = made[static_cast<std::size_t>(best)];
        if (std::abs(w.size - m.size) > same / 2) {
            out.push_back({Kind::Size, i, best});
        }
        if (w.plated != m.plated) {
            out.push_back({Kind::Plating, i, best});
        }
    }
    struct Pair {
        double by;
        int wanted, made;
    };
    std::vector<Pair> pairs;
    for (const int i : left) {
        const Bore& w = wanted[static_cast<std::size_t>(i)];
        for (const int k : where.meeting(round(middleOf(w.from, w.to), 2 * planar::kPerMm))) {
            if (!taken[static_cast<std::size_t>(k)] && isAlike(w, made[static_cast<std::size_t>(k)])) {
                pairs.push_back({apart(w, made[static_cast<std::size_t>(k)]), i, k});
            }
        }
    }
    std::ranges::stable_sort(pairs, {}, &Pair::by);
    for (const Pair& p : pairs) {
        if (const auto it = std::ranges::find(left, p.wanted); it != left.end() && !taken[static_cast<std::size_t>(p.made)]) {
            left.erase(it);
            taken[static_cast<std::size_t>(p.made)] = 1;
            out.push_back({Kind::Moved, p.wanted, p.made, std::llround(p.by)});
        }
    }
    for (const int i : left) {
        out.push_back({Kind::Missing, i, -1});
    }
    for (int k = 0; k < static_cast<int>(made.size()); ++k) {
        if (!taken[static_cast<std::size_t>(k)]) {
            out.push_back({Kind::TooMany, -1, k});
        }
    }
    return out;
}

std::optional<Lie> lieOf(std::span<const Bore> wanted, std::span<const Bore> made, Length same) {
    if (wanted.empty() || wanted.size() != made.size()) {
        return std::nullopt;
    }
    const auto boxOf = [](std::span<const Bore> bores) {
        Bounds box;
        for (const Bore& b : bores) {
            box.add(b.from);
            box.add(b.to);
        }
        return box;
    };
    const Bounds from = boxOf(wanted), to = boxOf(made);
    for (Lie lie : lies()) {
        const Bounds box = laid(from, lie);
        lie.by = to.low - box.low;
        if (!isNear(box.high + lie.by, to.high, same)) {
            continue;
        }
        std::vector<Bore> moved(wanted.begin(), wanted.end());
        for (Bore& b : moved) {
            b = ordered({laid(b.from, lie), laid(b.to, lie), b.size, b.plated});
        }
        if (boreFaults(moved, made, 2 * same).empty()) {
            return lie;
        }
    }
    return std::nullopt;
}

std::vector<Bore> boresOf(const Plot& plot) {
    std::vector<Bore> out;
    for (const Shape& s : plot.shapes) {
        const bool slot = s.kind == Shape::Stroke;
        out.push_back(ordered({slot ? s.edge.start : s.at, slot ? s.edge.end : s.at, s.diameter, s.plated.value_or(false)}));
    }
    return out;
}

// --- what is joined ------------------------------------------------------------------------------------

Joined::Joined(std::vector<Pieces> layers, std::span<const Bore> bores) : m_layers(std::move(layers)) {
    int count = 0;
    for (const Pieces& layer : m_layers) {
        m_first.push_back(count);
        count += static_cast<int>(layer.all().size());
    }
    m_up.resize(static_cast<std::size_t>(count));
    std::iota(m_up.begin(), m_up.end(), 0);
    for (const Bore& b : bores) {
        if (!b.plated) {
            continue;
        }
        // The middle, where pads are drawn without their hole, and the wall, which a track may just reach.
        const Length r = b.size / 2;
        int first = -1;
        for (const Point end : {b.from, b.to}) {
            for (const Point off : {Point{}, Point{r, 0}, Point{-r, 0}, Point{0, r}, Point{0, -r}}) {
                for (std::size_t layer = 0; layer < m_layers.size(); ++layer) {
                    if (const int piece = m_layers[layer].at(end + off); piece >= 0) {
                        const int root = find(m_first[layer] + piece);
                        if (first < 0) {
                            first = root;
                        } else {
                            m_up[static_cast<std::size_t>(root)] = find(first);
                        }
                    }
                }
            }
        }
    }
}

int Joined::find(int i) const {
    while (m_up[static_cast<std::size_t>(i)] != i) {
        int& up = m_up[static_cast<std::size_t>(i)];
        up = m_up[static_cast<std::size_t>(up)];
        i = up;
    }
    return i;
}

int Joined::at(int layer, Point p) const {
    const int piece = m_layers[static_cast<std::size_t>(layer)].at(p);
    return piece < 0 ? -1 : find(m_first[static_cast<std::size_t>(layer)] + piece);
}

// --- the edge ------------------------------------------------------------------------------------------

Within withinLines(const Plot& plot, Length same) {
    std::vector<Edge> edges;
    std::vector<Ring> rings;
    for (const Shape& s : plot.shapes) {
        if (s.kind != Shape::Stroke || s.clear) {
            continue;
        }
        if (s.edge.centre && s.edge.start == s.edge.end) {
            Ring ring;
            detail::append(ring, s.edge);
            rings.push_back(std::move(ring));
        } else if (s.edge.start != s.edge.end) {
            edges.push_back(s.edge);
        }
    }
    Within out;
    while (!edges.empty()) {
        const Edge first = edges.back();
        edges.pop_back();
        Ring ring{first.start};
        detail::append(ring, first);
        while (!isNear(ring.back(), ring.front(), same)) {
            const auto next = std::ranges::find_if(edges, [&](const Edge& e) { return isNear(e.start, ring.back(), same) || isNear(e.end, ring.back(), same); });
            if (next == edges.end()) {
                break;
            }
            Edge e = *next;
            edges.erase(next);
            if (!isNear(e.start, ring.back(), same)) {
                std::swap(e.start, e.end);
                e.clockwise = !e.clockwise;
            }
            detail::append(ring, e);
        }
        if (isNear(ring.back(), ring.front(), same)) {
            ring.pop_back();
            if (ring.size() > 2) {
                rings.push_back(std::move(ring));
            }
        } else if (!out.open) {
            out.open = ring.back();
        }
    }
    out.area = rings.empty() && !out.open ? plot.polygons() : Area::clean(rings); // some fill the board instead
    return out;
}

} // namespace bl::fabrication::read
