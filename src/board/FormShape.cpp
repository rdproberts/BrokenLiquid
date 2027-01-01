// The lines of a board's sketches in whole nanometres: which of them close, what they stand for, and what is wrong with them.

#include "board/Form.h"

#include "sketch/Geometry.h"
#include "sketch/Spline.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

namespace bl::board {
namespace {

using sketch::Curve;
using sketch::CurveType;
using sketch::Sketch;

// Straight lines in the place of an arc stay this near to it. With both ends rounded that is within half a micrometre.
constexpr double kChord = 490.0;

struct V { // nanometres, with fractions
    double x = 0.0, y = 0.0;
};
double lengthOf(V v) { return std::sqrt(v.x * v.x + v.y * v.y); }
V from(Point p) { return {static_cast<double>(p.x), static_cast<double>(p.y)}; }

Length whole(double nm) {
    // First to thousandths, which takes the noise away; then to the nearest, halves up.
    return static_cast<Length>(std::floor((std::floor(nm * 1000.0 + 0.5) + 500.0) / 1000.0));
}

// Halves the arc round (0, 0) that goes counter-clockwise from a to b until its chords are near enough, and calls add() for the
// places between the two. The ends may be at slightly different distances from the middle: the arc runs from one to the other.
void halve(V a, V b, double tolerance, const std::function<void(V)>& add) {
    const V sum{a.x + b.x, a.y + b.y}, chord{b.x - a.x, b.y - a.y};
    const double radius = (lengthOf(a) + lengthOf(b)) / 2.0;
    // The middle is across from the chord. For less than a quarter of a turn the sum of both points there is more exact.
    const bool narrow = a.x * b.y - a.y * b.x > 0.0 && a.x * b.x + a.y * b.y > 0.0;
    const V way = narrow ? sum : V{chord.y, -chord.x};
    const double length = lengthOf(way);
    if (!(length > 0.0) || (narrow && radius - length / 2.0 <= tolerance)) {
        return;
    }
    const V middle{way.x * (radius / length), way.y * (radius / length)};
    halve(a, middle, tolerance, add);
    add(middle);
    halve(middle, b, tolerance, add);
}

double cross(Point a, Point b, Point c) { // exact: nothing is further out than kBoardLimit
    return static_cast<double>((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
}
bool between(Point a, Point b, Point p) { // for a point that is in line with them
    return std::min(a.x, b.x) <= p.x && p.x <= std::max(a.x, b.x) && std::min(a.y, b.y) <= p.y && p.y <= std::max(a.y, b.y);
}
bool meet(Point a, Point b, Point c, Point d) {
    const double c1 = cross(a, b, c), c2 = cross(a, b, d), d1 = cross(c, d, a), d2 = cross(c, d, b);
    if (((c1 > 0) != (c2 > 0)) && c1 != 0 && c2 != 0 && ((d1 > 0) != (d2 > 0)) && d1 != 0 && d2 != 0) {
        return true;
    }
    return (c1 == 0 && between(a, b, c)) || (c2 == 0 && between(a, b, d)) || (d1 == 0 && between(c, d, a)) || (d2 == 0 && between(c, d, b));
}

double areaOf(const planar::Ring& ring) { // twice, positive counter-clockwise
    double sum = 0.0;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const Point a = ring[i] - ring[0], b = ring[(i + 1) % ring.size()] - ring[0];
        sum += static_cast<double>(a.x) * static_cast<double>(b.y) - static_cast<double>(a.y) * static_cast<double>(b.x);
    }
    return sum;
}
bool isInside(const planar::Ring& ring, Point p) { // even-odd, exact; a point on the line may be either
    bool in = false;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const Point a = ring[i].y < ring[j].y ? ring[i] : ring[j], b = ring[i].y < ring[j].y ? ring[j] : ring[i];
        if (a.y <= p.y && p.y < b.y && cross(a, b, p) > 0) {
            in = !in;
        }
    }
    return in;
}
planar::Bounds boxOf(const std::vector<Point>& points) {
    planar::Bounds box;
    for (const Point p : points) {
        box.add(p);
    }
    return box;
}
bool isWithin(const planar::Bounds& inner, const planar::Bounds& outer) { return outer.contains(inner.low) && outer.contains(inner.high); }

struct Way { // one curve of the sketch
    int curve = 0;
    std::vector<FormLine> lines;
    std::vector<Point> points; // both ends included; of a closed one the end is not said again
    bool closed = false;

    void turnRound() {
        std::ranges::reverse(lines);
        for (FormLine& line : lines) {
            std::swap(line.from, line.to);
            line.clockwise = !line.clockwise && line.centre;
        }
        std::ranges::reverse(points);
    }
};

Way arcWay(int curve, Point centre, Point from, Point to) {
    Way way{curve, {{curve, from, to, centre, false}}, arcPoints(centre, from, to), from == to};
    if (way.closed) {
        way.points.pop_back();
    }
    return way;
}
Way wayThrough(int curve, std::vector<Point> points, bool closed) { // straight from one to the next
    Way way{curve, {}, {}, closed};
    for (const Point p : points) {
        if (way.points.empty() || way.points.back() != p) {
            way.points.push_back(p);
        }
    }
    if (closed && way.points.size() > 1 && way.points.front() == way.points.back()) {
        way.points.pop_back();
    }
    const std::size_t count = way.points.size();
    for (std::size_t i = 0; i + (closed ? 0 : 1) < count; ++i) {
        way.lines.push_back({curve, way.points[i], way.points[(i + 1) % count], {}, false});
    }
    return way;
}

// An ellipse is a round one that was stretched, so its points are found on that.
std::vector<Point> ellipsePoints(const Sketch& s, const Curve& c) {
    const sketch::P2 centre = pointOf(s, c.center), major = pointOf(s, c.points[0]) - centre, minor = pointOf(s, c.points[1]) - centre;
    const double a = std::sqrt(major.x * major.x + major.y * major.y), b = std::sqrt(minor.x * minor.x + minor.y * minor.y);
    const double tolerance = kChord / (std::max(a, b) * 1e6);
    const auto onRound = [&](sketch::P2 p) {
        const sketch::P2 way = p - centre;
        const V v{(way.x * major.x + way.y * major.y) / (a * a), (way.x * minor.x + way.y * minor.y) / (b * b)};
        const double length = lengthOf(v);
        return V{v.x / length, v.y / length};
    };
    const auto place = [&](V v) { return sketchPoint(centre.x + major.x * v.x + minor.x * v.y, centre.y + major.y * v.x + minor.y * v.y); };
    std::vector<Point> out;
    const auto add = [&](V v) { out.push_back(place(v)); };
    if (sketch::hasEnds(c)) {
        const V from = onRound(pointOf(s, c.p1)), to = onRound(pointOf(s, c.p2));
        add(from);
        halve(from, to, tolerance, add);
        add(to);
        return out;
    }
    const V corners[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 0}};
    for (int i = 0; i < 4; ++i) {
        add(corners[i]);
        halve(corners[i], corners[i + 1], tolerance, add);
    }
    return out;
}

std::vector<Point> splinePoints(const Sketch& s, const Curve& c) {
    const auto spline = sketch::splineOf(s, c);
    if (!spline || spline->poles.empty()) {
        return {};
    }
    std::vector<Point> out;
    const auto at = [&](double t) { return spline->at(t); };
    const auto place = [](sketch::P2 p) { return sketchPoint(p.x, p.y); };
    const std::function<void(double, sketch::P2, double, sketch::P2, int)> split = [&](double t0, sketch::P2 a, double t1, sketch::P2 b, int depth) {
        const double t = (t0 + t1) / 2.0;
        const sketch::P2 middle = at(t), way = b - a, off = middle - a;
        const double chord = std::sqrt(way.x * way.x + way.y * way.y);
        const double away = chord > 0.0 ? std::abs(way.x * off.y - way.y * off.x) / chord : std::sqrt(off.x * off.x + off.y * off.y);
        // A curve that crosses its chord in the middle is not near it: the first pieces are always halved.
        if (depth >= 3 && (away * 1e6 <= kChord / 2.0 || depth > 24)) {
            return;
        }
        split(t0, a, t, middle, depth + 1);
        out.push_back(place(middle));
        split(t, middle, t1, b, depth + 1);
    };
    const double first = spline->first(), last = spline->last();
    double t0 = first;
    sketch::P2 a = at(t0);
    out.push_back(place(a));
    for (const double knot : spline->knots) {
        if (knot > t0 && knot <= last) {
            const sketch::P2 b = at(knot);
            split(t0, a, knot, b, 0);
            out.push_back(place(b));
            t0 = knot, a = b;
        }
    }
    return out;
}

// What a sketch draws, chained by the ends that meet.
struct Chain {
    std::vector<Way> ways;
    bool closed = false;

    std::vector<Point> points() const {
        std::vector<Point> out;
        for (const Way& way : ways) {
            out.insert(out.end(), way.points.begin(), way.closed ? way.points.end() : way.points.end() - 1);
        }
        if (!closed) {
            out.push_back(ways.back().points.back());
        }
        return out;
    }
    std::vector<FormLine> lines() const {
        std::vector<FormLine> out;
        for (const Way& way : ways) {
            out.insert(out.end(), way.lines.begin(), way.lines.end());
        }
        return out;
    }
};

struct Traced {
    std::vector<Chain> chains;
    QList<Fault> faults; // without the sketch they are in
};

bool isFar(sketch::P2 p) {
    const double limit = planar::toMm(kBoardLimit);
    return !(std::abs(p.x) <= limit && std::abs(p.y) <= limit);
}

Traced chainsOf(const Sketch& s) {
    Traced out;
    std::vector<const Curve*> curves;
    for (const Curve& c : s.curves()) {
        if (c.construction || c.text) {
            continue;
        }
        const std::vector<sketch::P2> along = sketch::tessellate(s, c, 0.3);
        if (const auto far = std::ranges::find_if(along, isFar); far != along.end()) {
            const auto inside = [](double mm) { return std::isfinite(mm) ? sketchLength(std::clamp(mm, -planar::toMm(planar::kLimit), planar::toMm(planar::kLimit))) : 0; };
            out.faults.append({.kind = Fault::Kind::TooFar, .at = {inside(far->x), inside(far->y)}, .one = c.id});
            continue;
        }
        curves.push_back(&c);
    }
    for (const sketch::Text& text : s.texts()) {
        if (!text.construction && !text.curves.empty()) {
            const sketch::P2 at = text.anchor ? sketch::pointOf(s, text.anchor) : sketch::midpointOf(s, *s.curve(text.along));
            if (!isFar(at)) {
                out.faults.append({.kind = Fault::Kind::Text, .at = sketchPoint(at.x, at.y), .one = text.id});
            }
        }
    }

    // Ends that are a micrometre from one that was there before are at its place.
    struct Node {
        Point at;
        std::vector<std::size_t> ways; // that end here; twice for one that comes back
    };
    std::vector<Node> nodes;
    std::map<Point, std::size_t> places;
    const auto nodeAt = [&](Point p) {
        for (auto it = places.lower_bound({p.x - kJoined, -planar::kLimit}); it != places.end() && it->first.x <= p.x + kJoined; ++it) {
            if (std::abs(it->first.y - p.y) <= kJoined) {
                return it->second;
            }
        }
        places.emplace(p, nodes.size());
        nodes.push_back({p, {}});
        return nodes.size() - 1;
    };

    std::vector<Way> ways;
    std::vector<std::pair<std::size_t, std::size_t>> ends; // of the ways that have any
    const auto place = [&](sketch::Id id) { return sketchPoint(sketch::pointOf(s, id).x, sketch::pointOf(s, id).y); };
    for (const Curve* c : curves) {
        if (!sketch::hasEnds(*c)) {
            Way way;
            if (c->type == CurveType::Circle) {
                const Point centre = place(c->center), start = centre + Point{sketchLength(c->radius), 0};
                if (start == centre) {
                    continue;
                }
                way = arcWay(c->id, centre, start, start);
            } else {
                way = wayThrough(c->id, c->type == CurveType::Ellipse ? ellipsePoints(s, *c) : splinePoints(s, *c), true);
            }
            if (way.points.size() > 2) {
                out.chains.push_back({{std::move(way)}, true});
            }
            continue;
        }
        const std::size_t first = nodeAt(place(c->p1)), last = nodeAt(place(c->p2));
        const Point from = nodes[first].at, to = nodes[last].at;
        Way way;
        if (c->type == CurveType::Line) {
            way = wayThrough(c->id, {from, to}, false);
        } else if (c->type == CurveType::Arc) {
            if (first == last && sketch::arcSweep(s, *c) < 3.0) {
                continue; // nothing of it is left
            }
            way = arcWay(c->id, place(c->center), from, to);
        } else {
            std::vector<Point> points = c->type == CurveType::Ellipse ? ellipsePoints(s, *c) : splinePoints(s, *c);
            if (points.size() < 2) {
                continue;
            }
            points.front() = from, points.back() = to;
            way = wayThrough(c->id, std::move(points), first == last);
        }
        if (first == last) {
            way.closed = true;
            if (way.points.size() > 2) {
                out.chains.push_back({{std::move(way)}, true});
            }
            continue;
        }
        nodes[first].ways.push_back(ways.size());
        nodes[last].ways.push_back(ways.size());
        ways.push_back(std::move(way));
        ends.emplace_back(first, last);
    }

    std::vector<char> used(ways.size(), 0);
    const auto walk = [&](std::size_t start, std::size_t node) { // from this node along this way, as far as it is clear how to go on
        Chain chain;
        const std::size_t begin = node;
        for (std::size_t at = start;;) {
            used[at] = 1;
            Way way = ways[at];
            const bool forward = ends[at].first == node;
            if (!forward) {
                way.turnRound();
            }
            node = forward ? ends[at].second : ends[at].first;
            chain.ways.push_back(std::move(way));
            const auto& here = nodes[node].ways;
            if (here.size() != 2) {
                return chain;
            }
            const std::size_t next = here[0] == at ? here[1] : here[0];
            if (used[next]) {
                chain.closed = node == begin;
                return chain;
            }
            at = next;
        }
    };
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        const auto& here = nodes[n].ways;
        if (here.size() == 2) {
            continue;
        }
        if (here.size() > 2) {
            out.faults.append({.kind = Fault::Kind::Branch, .at = nodes[n].at, .one = ways[here.front()].curve, .count = static_cast<int>(here.size())});
        }
        for (const std::size_t w : here) {
            if (!used[w]) {
                out.chains.push_back(walk(w, n));
            }
        }
    }
    for (std::size_t w = 0; w < ways.size(); ++w) {
        if (!used[w]) {
            out.chains.push_back(walk(w, ends[w].first));
        }
    }

    // Loose ends, the nearest two together.
    std::vector<std::pair<Point, int>> loose;
    for (const Node& node : nodes) {
        if (node.ways.size() == 1) {
            loose.emplace_back(node.at, ways[node.ways.front()].curve);
        }
    }
    const auto away = [](Point a, Point b) { return lengthOf(from(b - a)); };
    while (loose.size() > 1) {
        std::size_t one = 0, other = 1;
        if (loose.size() <= 200) { // with more of them nobody reads which goes with which
            for (std::size_t i = 0; i < loose.size(); ++i) {
                for (std::size_t k = i + 1; k < loose.size(); ++k) {
                    if (away(loose[i].first, loose[k].first) < away(loose[one].first, loose[other].first)) {
                        one = i, other = k;
                    }
                }
            }
        }
        out.faults.append({.kind = Fault::Kind::Gap, .at = loose[one].first, .to = loose[other].first, .one = loose[one].second, .other = loose[other].second});
        loose.erase(loose.begin() + static_cast<std::ptrdiff_t>(other));
        loose.erase(loose.begin() + static_cast<std::ptrdiff_t>(one));
    }
    if (!loose.empty()) { // one end stands beside a place where several lines meet
        out.faults.append({.kind = Fault::Kind::Gap, .at = loose[0].first, .to = loose[0].first, .one = loose[0].second, .other = loose[0].second});
    }
    return out;
}

FormLoop loopOf(Chain chain) {
    FormLoop loop;
    loop.ring = chain.points();
    if (areaOf(loop.ring) < 0.0) {
        if (chain.ways.size() > 1) { // the first one stays the first
            std::reverse(chain.ways.begin() + 1, chain.ways.end());
        }
        for (Way& way : chain.ways) {
            way.turnRound();
        }
        loop.ring = chain.points();
    }
    loop.lines = chain.lines();
    return loop;
}

int curveOf(const FormLoop& loop) { return std::ranges::min_element(loop.lines, {}, &FormLine::curve)->curve; }

// A round hole or a slot, if it is one.
std::optional<BoardHole> holeOf(const FormLoop& loop) {
    const auto& lines = loop.lines;
    BoardHole hole{.curve = curveOf(loop)};
    const auto near = [](Point a, Point b) { return std::abs(a.x - b.x) <= kJoined && std::abs(a.y - b.y) <= kJoined; };
    const auto across = [](const FormLine& arc) { return whole(lengthOf(from(arc.to - arc.from))); };
    const auto isHalf = [&](const FormLine& arc) {
        return arc.centre && !arc.clockwise && near(*arc.centre + *arc.centre, arc.from + arc.to);
    };
    if (lines.size() == 1 && lines[0].centre) {
        hole.from = hole.to = *lines[0].centre;
        hole.size = 2 * whole(lengthOf(from(lines[0].from - hole.from)));
        return hole;
    }
    if (lines.size() == 2 && lines[0].centre && lines[1].centre && !lines[0].clockwise && !lines[1].clockwise && near(*lines[0].centre, *lines[1].centre)) {
        hole.from = hole.to = *lines[0].centre;
        hole.size = 2 * whole(lengthOf(from(lines[0].from - hole.from)));
        return hole;
    }
    if (lines.size() == 4) {
        const std::size_t first = lines[0].centre ? 0 : 1;
        const FormLine &a = lines[first], &b = lines[first + 2];
        const auto isStraightOn = [&] { // the ends stand across the way between them
            const V way = from(*b.centre - *a.centre), end = from(a.to - a.from);
            return std::abs(way.x * end.x + way.y * end.y) <= static_cast<double>(kJoined) * lengthOf(way);
        };
        if (isHalf(a) && isHalf(b) && !lines[first ^ 1].centre && !lines[(first ^ 1) + 2].centre && std::abs(across(a) - across(b)) <= kJoined && *a.centre != *b.centre && isStraightOn()) {
            hole.from = std::min(*a.centre, *b.centre), hole.to = std::max(*a.centre, *b.centre);
            hole.size = across(a);
            return hole;
        }
    }
    return {};
}

// Where closed lines cross or touch, one place for each two of them and for each with itself.
std::map<std::pair<std::size_t, std::size_t>, Point> crossings(const std::vector<FormLoop>& loops) {
    struct Piece {
        Point a, b;
        planar::Bounds box;
        std::size_t loop, at;
    };
    std::vector<Piece> pieces;
    for (std::size_t l = 0; l < loops.size(); ++l) {
        const planar::Ring& ring = loops[l].ring;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const Point a = ring[i], b = ring[(i + 1) % ring.size()];
            planar::Bounds box;
            box.add(a);
            box.add(b);
            pieces.push_back({a, b, box, l, i});
        }
    }
    std::ranges::sort(pieces, {}, [](const Piece& p) { return std::tuple(p.box.low.x, p.loop, p.at); });
    std::map<std::pair<std::size_t, std::size_t>, Point> found;
    std::vector<const Piece*> open;
    for (const Piece& p : pieces) {
        std::erase_if(open, [&](const Piece* o) { return o->box.high.x < p.box.low.x; });
        for (const Piece* o : open) {
            if (o->box.high.y < p.box.low.y || p.box.high.y < o->box.low.y) {
                continue;
            }
            const std::pair key{std::min(o->loop, p.loop), std::max(o->loop, p.loop)};
            if (found.contains(key)) {
                continue;
            }
            if (o->loop == p.loop) {
                const std::size_t count = loops[p.loop].ring.size();
                if ((o->at + 1) % count == p.at || (p.at + 1) % count == o->at) { // they meet, but may not go back over each other
                    const Piece &one = (o->at + 1) % count == p.at ? *o : p, &two = &one == o ? p : *o;
                    const Point in = one.b - one.a, on = two.b - two.a;
                    if (cross(one.a, one.b, two.b) == 0 && static_cast<double>(in.x) * static_cast<double>(on.x) + static_cast<double>(in.y) * static_cast<double>(on.y) < 0) {
                        found.emplace(key, one.b);
                    }
                    continue;
                }
            }
            if (meet(o->a, o->b, p.a, p.b)) {
                // Near enough to look there: where the longer one is crossed, or the end that touches it.
                const double c1 = cross(o->a, o->b, p.a), c2 = cross(o->a, o->b, p.b);
                const double t = c1 == c2 ? 0.0 : std::clamp(c1 / (c1 - c2), 0.0, 1.0);
                found.emplace(key, p.a + Point{whole(t * static_cast<double>(p.b.x - p.a.x)), whole(t * static_cast<double>(p.b.y - p.a.y))});
            }
        }
        open.push_back(&p);
    }
    return found;
}

} // namespace

Length sketchLength(double mm) { return whole(mm * 1e6); }
Point sketchPoint(double x, double y) { return {sketchLength(x), sketchLength(y)}; }

std::vector<Point> arcPoints(Point centre, Point from, Point to) {
    std::vector<Point> out{from};
    const auto add = [&](V v) { out.push_back(centre + Point{whole(v.x), whole(v.y)}); };
    const V a = board::from(from - centre), b = board::from(to - centre);
    if (from == to) { // by quarters, so that a circle has its four sides exactly where they are
        const V corners[] = {a, {-a.y, a.x}, {-a.x, -a.y}, {a.y, -a.x}, a};
        for (int i = 0; i < 4; ++i) {
            halve(corners[i], corners[i + 1], kChord, add);
            if (i < 3) {
                add(corners[i + 1]);
            }
        }
    } else {
        halve(a, b, kChord, add);
    }
    out.push_back(to);
    out.erase(std::ranges::unique(out).begin(), out.end());
    return out;
}

FormShape shapeOf(const Sketch& sketch, const QMap<int, HoleNote>& notes) {
    using Kind = Fault::Kind;
    FormShape out;
    out.notes = notes;
    Traced drawn = chainsOf(sketch);
    out.faults = std::move(drawn.faults);
    planar::Bounds looseBox;
    std::vector<FormLoop> loops;
    for (Chain& chain : drawn.chains) {
        if (chain.closed) {
            loops.push_back(loopOf(std::move(chain)));
            continue;
        }
        for (const Point p : chain.points()) {
            looseBox.add(p);
        }
        const std::vector<FormLine> lines = chain.lines();
        out.loose.insert(out.loose.end(), lines.begin(), lines.end());
    }
    if (loops.empty() && out.loose.empty()) {
        if (out.faults.isEmpty()) {
            out.faults.append({.kind = Kind::Empty});
        }
        return out;
    }
    // The largest one is the edge, unless something that does not close goes round it.
    std::ranges::stable_sort(loops, [](const FormLoop& a, const FormLoop& b) { return areaOf(a.ring) > areaOf(b.ring); });
    std::vector<planar::Bounds> boxes;
    for (const FormLoop& loop : loops) {
        boxes.push_back(boxOf(loop.ring));
    }
    const bool closes = !loops.empty() && (looseBox.empty() || isWithin(looseBox, boxes[0]));
    std::vector<std::optional<BoardHole>> holes(loops.size());
    for (std::size_t i = closes ? 1 : 0; i < loops.size(); ++i) {
        holes[i] = holeOf(loops[i]);
        if (holes[i]) { // from the sketch itself: the ends of an arc are whole nanometres already, each rounded its own way
            const auto arc = std::ranges::find_if(loops[i].lines, [](const FormLine& l) { return l.centre.has_value(); });
            const sketch::Curve* c = sketch.curve(arc->curve);
            if (c && (c->type == sketch::CurveType::Circle || c->type == sketch::CurveType::Arc)) {
                const Length exact = sketchLength(2.0 * sketch::radiusOf(sketch, *c));
                holes[i]->size = std::abs(exact - holes[i]->size) <= 4 * kJoined ? exact : holes[i]->size;
            }
        }
        loops[i].kind = holes[i] ? FormLoop::Kind::Hole : FormLoop::Kind::CutOut;
    }
    if (closes) {
        loops[0].kind = FormLoop::Kind::Edge;
    }
    const auto met = crossings(loops);
    std::vector<char> lost(loops.size(), 0); // not to be cut
    bool whole = closes;
    for (const auto& [pair, at] : met) {
        const auto [i, k] = pair;
        Fault fault{.at = at, .one = curveOf(loops[k]), .other = curveOf(loops[i])};
        if (i == k) {
            fault.kind = Kind::Crossing;
            (i == 0 && closes ? whole = false : lost[i] = 1);
        } else {
            fault.kind = i == 0 && closes ? Kind::OverEdge : Kind::Together;
        }
        out.faults.append(fault);
    }
    for (std::size_t i = closes ? 1 : 0; i < loops.size(); ++i) {
        const auto crosses = [&](std::size_t k) { return met.contains({std::min(i, k), std::max(i, k)}); };
        const Point p = loops[i].ring[0];
        if (closes && !crosses(0) && !isInside(loops[0].ring, p)) {
            out.faults.append({.kind = Kind::Outside, .at = p, .one = curveOf(loops[i])});
            lost[i] = 1;
            continue;
        }
        for (std::size_t k = closes ? 1 : 0; k < i; ++k) { // larger ones
            if (!crosses(k) && isWithin(boxes[i], boxes[k]) && isInside(loops[k].ring, p)) {
                out.faults.append({.kind = Kind::Inside, .at = p, .one = curveOf(loops[i]), .other = curveOf(loops[k])});
                break;
            }
        }
    }
    if (whole) {
        std::vector<planar::Area> cuts;
        for (std::size_t i = 1; i < loops.size(); ++i) {
            if (loops[i].kind == FormLoop::Kind::CutOut && !lost[i]) {
                cuts.emplace_back(loops[i].ring);
            }
        }
        out.board = planar::Area(loops[0].ring);
        if (!cuts.empty()) {
            out.board = out.board.subtract(cuts);
        }
    }
    for (std::optional<BoardHole>& hole : holes) {
        if (hole) {
            const HoleNote note = notes.value(hole->curve);
            hole->name = note.name, hole->plated = note.plated;
            out.holes.append(*hole);
        }
    }
    std::ranges::sort(out.holes, {}, &BoardHole::curve);
    out.loops = std::move(loops);
    return out;
}

std::vector<FormLoop> closedLoops(const Sketch& sketch, QList<Fault>* faults) {
    Traced drawn = chainsOf(sketch);
    std::vector<FormLoop> loops;
    bool good = true;
    for (Chain& chain : drawn.chains) {
        if (chain.closed) {
            loops.push_back(loopOf(std::move(chain)));
        } else {
            good = false;
        }
    }
    for (const auto& [pair, at] : crossings(loops)) {
        drawn.faults.append({.kind = pair.first == pair.second ? Fault::Kind::Crossing : Fault::Kind::Together, .at = at,
                             .one = curveOf(loops[pair.second]), .other = curveOf(loops[pair.first])});
        good = false;
    }
    if (loops.empty() && drawn.faults.isEmpty()) {
        drawn.faults.append({.kind = Fault::Kind::Empty});
    }
    if (faults) {
        *faults = std::move(drawn.faults);
    }
    if (!good) {
        return {};
    }
    std::ranges::stable_sort(loops, [](const FormLoop& a, const FormLoop& b) { return areaOf(a.ring) > areaOf(b.ring); });
    return loops;
}

QList<Point> oneOutline(const std::vector<FormLoop>& loops) {
    if (loops.empty()) {
        return {};
    }
    QList<Point> out(loops[0].ring.begin(), loops[0].ring.end());
    if (loops.size() > 1) {
        out.append(out.front());
        for (std::size_t i = 1; i < loops.size(); ++i) { // from each to the next, and at the end all the way back
            const planar::Ring& ring = loops[i].ring;
            out.append(QList<Point>(ring.begin(), ring.end()));
            out.append(ring.front());
        }
        for (std::size_t i = loops.size() - 1; i-- > 1;) {
            out.append(loops[i].ring.front());
        }
    }
    return out;
}

} // namespace bl::board
