#include "electrical/PageWires.h"

#include "electrical/LineIndex.h"

#include <QObject>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <queue>
#include <tuple>
#include <unordered_map>

namespace bl::electrical {
namespace {
using Coord = std::int64_t;
Coord distance(Point a, Point b) {
    return std::abs(a.x - b.x) + std::abs(a.y - b.y);
}
bool between(Coord x, Coord a, Coord b) {
    return x >= std::min(a, b) && x <= std::max(a, b);
}
bool upright(const Line& l) {
    return l.from.x == l.to.x;
}
bool slanted(const Line& l) {
    return l.from.x != l.to.x && l.from.y != l.to.y;
}

bool cuts(Point a, Point b, const WireBox& box) {
    return std::max(a.x, b.x) > box.low.x && std::min(a.x, b.x) < box.high.x &&
           std::max(a.y, b.y) > box.low.y && std::min(a.y, b.y) < box.high.y;
}

// Without points in the middle of a straight stretch, nor a way out and back.
void append(std::vector<Point>& points, Point p) {
    if (!points.empty() && points.back() == p)
        return;
    if (points.size() >= 2) {
        const auto a = points[points.size() - 2], b = points.back();
        if ((a.x == b.x && b.x == p.x) || (a.y == b.y && b.y == p.y) || onWire({{}, a, p}, b)) {
            points.pop_back();
            return append(points, p);
        }
    }
    points.push_back(p);
}

void lay(QList<Line>& lines, const std::vector<Point>& path, QUuid id = {}) {
    for (size_t i = 1; i < path.size(); ++i) {
        if (path[i - 1] == path[i])
            continue;
        lines.append({id.isNull() ? QUuid::createUuid() : id, path[i - 1], path[i]});
        id = {};
    }
}

// What is in the way, by the squares of the page it lies in: a path is asked for thousands of short steps.
class Room {
public:
    explicit Room(const WireSpace& space) : m_boxes(space.boxes) {
        for (int i = 0; i < int(m_boxes.size()); ++i)
            each(m_boxes[i].low, m_boxes[i].high, [&](Square& s) { s.boxes.push_back(i); });
        for (const auto& pin : space.pins)
            each(pin, pin, [&](Square& s) { s.pins.push_back(pin); });
        for (const auto& line : space.lines)
            add(line, -1);
    }
    // A wire of this net. A path of the same net may meet it.
    void add(const Line& line, int net) {
        if (line.bus || line.from == line.to)
            return;
        const int i = int(m_lines.size());
        m_lines.push_back({line, net});
        each(line.from, line.to, [&](Square& s) { s.lines.push_back(i); });
    }
    void add(const std::vector<Point>& path, int net) {
        for (size_t i = 1; i < path.size(); ++i)
            add(Line{{}, path[i - 1], path[i]}, net);
    }

    // Straight from p to q on the way from a to b.
    bool clear(Point p, Point q, Point a, Point b, int net) const {
        const Line way{{}, p, q};
        bool free = true;
        const auto meets = [&](Point at) { return at != a && at != b && onWire(way, at); };
        each(p, q, [&](const Square& s) {
            free = free && std::ranges::none_of(s.boxes, [&](int i) { return cuts(p, q, m_boxes[i]); }) &&
                   std::ranges::none_of(s.pins, meets) && std::ranges::none_of(s.lines, [&](int i) {
                       const auto& [line, other] = m_lines[i];
                       return (other < 0 || other != net) && (meets(line.from) || meets(line.to));
                   });
        });
        return free;
    }
    bool corner(Point at, int net) const {
        bool free = true;
        each(at, at, [&](const Square& s) {
            free = free && std::ranges::none_of(s.lines, [&](int i) {
                       const auto& [line, other] = m_lines[i];
                       return (other < 0 || other != net) && onWire(line, at);
                   });
        });
        return free;
    }
    bool clear(const std::vector<Point>& path, int net) const {
        for (size_t i = 1; i < path.size(); ++i)
            if (!clear(path[i - 1], path[i], path.front(), path.back(), net) ||
                (i + 1 < path.size() && !corner(path[i], net)))
                return false;
        return path.size() > 1;
    }
    bool inside(Point p) const {
        return std::ranges::any_of(m_boxes, [&](const auto& box) { return cuts(p, p, box); });
    }

private:
    struct Square {
        std::vector<int> boxes, lines;
        std::vector<Point> pins;
    };
    static constexpr Coord kSide = 8 * kGrid;
    static std::uint64_t key(Coord x, Coord y) { return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y); }
    static Coord square(Coord v) { return v >= 0 ? v / kSide : -((kSide - 1 - v) / kSide); }
    template <class Do> static void squares(Point a, Point b, Do&& act) {
        for (Coord x = square(std::min(a.x, b.x)); x <= square(std::max(a.x, b.x)); ++x)
            for (Coord y = square(std::min(a.y, b.y)); y <= square(std::max(a.y, b.y)); ++y)
                act(key(x, y));
    }
    template <class Do> void each(Point a, Point b, Do&& act) {
        squares(a, b, [&](auto k) { act(m_squares[k]); });
    }
    template <class Do> void each(Point a, Point b, Do&& act) const {
        squares(a, b, [&](auto k) {
            if (const auto it = m_squares.find(k); it != m_squares.end())
                act(it->second);
        });
    }
    std::vector<WireBox> m_boxes;
    std::vector<std::pair<Line, int>> m_lines;
    std::unordered_map<std::uint64_t, Square> m_squares;
};

std::vector<Point> pathIn(const Room& room, Point a, Point b, int net, bool verticalFirst) {
    if (a == b)
        return {a};
    if ((a.x == b.x || a.y == b.y) && room.clear(a, b, a, b, net))
        return {a, b};
    for (bool up : {verticalFirst, !verticalFirst}) {
        std::vector<Point> path{a};
        append(path, up ? Point{a.x, b.y} : Point{b.x, a.y});
        append(path, b);
        if (room.clear(path, net))
            return path;
    }
    if (room.inside(a) || room.inside(b))
        return {};
    // A* on an implicit grid, adding the target's row and column for
    // off-grid terminals. A turn costs half a step to avoid staircases.
    using State = std::pair<Point, int>;
    using Entry = std::tuple<Coord, Coord, State>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    std::map<State, std::pair<Coord, State>> reached;
    const State start{a, 2};
    queue.emplace(distance(a, b), 0, start);
    reached[start] = {0, start};
    while (!queue.empty() && reached.size() < 24000) {
        const auto [score, cost, current] = queue.top();
        queue.pop();
        const auto [p, axis] = current;
        const auto [best, last] = reached.at(current);
        if (cost != best)
            continue;
        if (p == b) {
            std::vector<Point> path;
            for (auto at = current; at != start; at = reached.at(at).second)
                append(path, at.first);
            append(path, a);
            std::ranges::reverse(path);
            return path;
        }
        const bool turns = p == a || room.corner(p, net);
        for (auto d : {Point{kGrid, 0}, Point{-kGrid, 0}, Point{0, kGrid}, Point{0, -kGrid}}) {
            const int dir = d.x ? 0 : 1;
            if (axis != 2 && dir != axis && !turns)
                continue;
            Point q = p + d;
            if (d.x && p.x != b.x && between(b.x, p.x, q.x))
                q.x = b.x;
            if (d.y && p.y != b.y && between(b.y, p.y, q.y))
                q.y = b.y;
            if (q == last.first)
                continue;
            const State next{q, dir};
            const auto price = cost + distance(p, q) + (axis != 2 && dir != axis ? kGrid / 2 : 0);
            if (std::abs(q.x) > kPageLimit || std::abs(q.y) > kPageLimit)
                continue;
            if (const auto it = reached.find(next); it != reached.end() && it->second.first <= price)
                continue;
            if (!room.clear(p, q, a, b, net))
                continue;
            reached[next] = {price, current};
            queue.emplace(price + distance(q, b), price, next);
        }
    }
    return {};
}

// Keep every terminal and T as an endpoint, long enough to remove
// duplicate stretches even when the two strokes only partly coincide.
// `origin`: for each piece the line it was cut from.
QList<Line> pieces(const Page& page, const std::set<Point>& more, bool retainOwner = false,
                   std::vector<int>* origin = nullptr) {
    std::vector<Point> columns(more.begin(), more.end());
    for (const auto& l : page.lines)
        if (!l.bus) {
            columns.push_back(l.from);
            columns.push_back(l.to);
        }
    for (const auto& j : page.junctions)
        columns.push_back(j.at);
    const auto byRow = [](Point a, Point b) { return std::tie(a.y, a.x) < std::tie(b.y, b.x); };
    std::ranges::sort(columns);
    columns.erase(std::ranges::unique(columns).begin(), columns.end());
    auto rows = columns;
    std::ranges::sort(rows, byRow);
    std::set<std::pair<Point, Point>> seen;
    QList<Line> result;
    const auto keep = [&](Line line, int from) {
        result.append(line);
        if (origin)
            origin->push_back(from);
    };
    for (int n = 0; n < page.lines.size(); ++n) {
        const auto& l = page.lines[n];
        if (l.bus) {
            keep(l, n);
            continue;
        }
        if (l.from == l.to)
            continue;
        const auto [lo, hi] = std::minmax(l.from, l.to);
        Point prev = lo;
        auto id = l.id;
        const auto stop = [&](Point p) {
            if (p == lo || !onWire(l, p))
                return;
            if (seen.emplace(prev, p).second) {
                keep({id.isNull() ? QUuid::createUuid() : id, prev, p}, n);
                if (!retainOwner)
                    id = {};
            }
            prev = p;
        };
        if (l.from.y == l.to.y)
            for (auto it = std::ranges::lower_bound(rows, lo, byRow); it != rows.end() && !byRow(hi, *it); ++it)
                stop(*it);
        else
            for (auto it = std::ranges::lower_bound(columns, lo); it != columns.end() && *it <= hi; ++it)
                stop(*it);
    }
    return result;
}

// All that holds a wire but labels: these go with it.
std::set<Point> terminals(const Page& page, const PinsOf& pins) {
    std::set<Point> all;
    for (const auto& s : page.symbols)
        for (const auto& p : pins(s))
            all.insert(s.pose.apply(p.at));
    for (const auto& s : page.supplies)
        all.insert(s.pose.at);
    for (const auto& box : page.uses)
        for (const auto& pin : box.pins)
            all.insert(box.at + pin.at);
    return all;
}

// Compare the partitions of the same terminals. Piece numbers themselves
// are local to one walk, and may change when just one corner is added.
struct Compared {
    bool cut = false, joined = false, met = false; // met: what had no connection has one
};
Compared compare(const Page& a, const Joints& left, const Page& b, const PinsOf& pins) {
    const auto right = jointsOf(b, pins);
    Compared result;
    // By piece: how many things of its own it has, and whether they are on a wire.
    std::vector<int> things(left.wires.size()), drawn(left.wires.size());
    std::vector<int> others(right.wires.size());
    const auto count = [](const Page& page, const Joints& j, std::vector<int>& to) {
        for (const auto& symbol : j.pins)
            for (int piece : symbol)
                ++to[piece];
        for (int piece : j.supplies)
            ++to[piece];
        for (size_t i = 0; i < j.labels.size(); ++i)
            if (!isBus(page.labels[i].text))
                ++to[j.labels[i]];
        for (size_t i = 0; i < j.blockPins.size(); ++i)
            for (size_t k = 0; k < j.blockPins[i].size(); ++k)
                if (!isBus(page.uses[i].pins[k].name))
                    ++to[j.blockPins[i][k]];
    };
    count(a, left, things);
    count(b, right, others);
    for (int i = 0; i < a.lines.size(); ++i)
        if (!a.lines[i].bus)
            ++drawn[left.lines[i]];
    std::map<int, int> forward, back;
    const auto pair = [&](int x, int y) {
        // One open pin or a loose wire is no net yet, so meeting something joins none.
        if (things[x] + (drawn[x] ? 1 : 0) < 2) {
            result.met |= others[y] > things[x];
            return;
        }
        result.cut |= forward.emplace(x, y).first->second != y;
        result.joined |= back.emplace(y, x).first->second != x;
    };
    QHash<QUuid, int> now;
    for (int i = 0; i < b.lines.size(); ++i)
        if (!b.lines[i].bus)
            now.insert(b.lines[i].id, right.lines[i]);
    for (int i = 0; i < a.lines.size(); ++i)
        if (const auto it = now.constFind(a.lines[i].id); it != now.cend())
            pair(left.lines[i], *it);
    for (size_t i = 0; i < left.pins.size(); ++i)
        for (size_t j = 0; j < left.pins[i].size(); ++j)
            pair(left.pins[i][j], right.pins[i][j]);
    for (size_t i = 0; i < left.supplies.size(); ++i)
        pair(left.supplies[i], right.supplies[i]);
    for (size_t i = 0; i < left.labels.size(); ++i)
        if (!isBus(a.labels[i].text))
            pair(left.labels[i], right.labels[i]);
    for (size_t i = 0; i < left.blockPins.size(); ++i)
        for (size_t j = 0; j < left.blockPins[i].size(); ++j)
            if (!isBus(a.uses[i].pins[j].name))
                pair(left.blockPins[i][j], right.blockPins[i][j]);
    // An open pin that comes to the net of another pin of its symbol: the part would be shorted.
    for (size_t i = 0; result.met && i < left.pins.size(); ++i) {
        std::map<int, int> nets;
        for (size_t j = 0; j < left.pins[i].size(); ++j)
            result.joined |= nets.emplace(right.pins[i][j], left.pins[i][j]).first->second != left.pins[i][j];
    }
    return result;
}
} // namespace

bool onWire(const Line& l, Point p) {
    if (l.bus || !between(p.x, l.from.x, l.to.x) || !between(p.y, l.from.y, l.to.y))
        return false;
    const auto d = l.to - l.from, q = p - l.from;
    return d.x * q.y == d.y * q.x;
}

std::vector<Point> wirePath(Point a, Point b, const WireSpace& space, bool verticalFirst) {
    return pathIn(Room(space), a, b, -1, verticalFirst);
}

void avoidOthers(WireSpace& space, const Page& page, const PinsOf& pins, Point a, Point b) {
    // Two names there tell which pieces they are on.
    auto probe = page;
    probe.labels = {{.at = a}, {.at = b}};
    const auto joints = jointsOf(probe, pins);
    for (int i = 0; i < page.lines.size(); ++i)
        if (!page.lines[i].bus && joints.lines[i] != joints.labels[0] && joints.lines[i] != joints.labels[1])
            space.lines.push_back(page.lines[i]);
}

std::optional<Point> wireSnap(const Page& page, const WireSpace& space, Point at, double reach) {
    std::optional<Point> best;
    const auto test = [&](Point p) {
        const auto d = std::hypot(double(p.x - at.x), double(p.y - at.y));
        if (d <= reach) {
            best = p;
            reach = d;
        }
    };
    for (auto pin : space.pins)
        test(pin);
    if (best)
        return best;
    for (const auto& l : page.lines) {
        if (l.bus || l.from == l.to)
            continue;
        const auto d = l.to - l.from, v = at - l.from;
        const auto n = std::gcd(d.x, d.y);
        const double t = (double(v.x) * d.x + double(v.y) * d.y) / (double(d.x) * d.x + double(d.y) * d.y);
        const auto k = std::llround(std::clamp(t, 0., 1.) * n);
        auto p = l.from + Point{d.x / n * k, d.y / n * k};
        if (d.x == 0 || d.y == 0) {
            auto& along = d.x ? p.x : p.y;
            along = std::llround(double(along) / kGrid) * kGrid;
        }
        if (onWire(l, p))
            test(p);
        test(l.from);
        test(l.to);
    }
    return best;
}

void addWire(Page& page, const std::vector<Point>& points) {
    lay(page.lines, points);
    page.lines = pieces(page, {});
}

bool splitWireAt(Page& page, QUuid id, Point at) {
    for (auto& l : page.lines) {
        if (l.id != id || !onWire(l, at) || l.from == at || l.to == at)
            continue;
        const auto end = l.to;
        l.to = at;
        page.lines.append({QUuid::createUuid(), at, end});
        return true;
    }
    return false;
}

std::optional<Point> middleOfWire(const Page& page, QUuid id) {
    const auto it = std::ranges::find(page.lines, id, &Line::id);
    if (it == page.lines.end() || it->bus || slanted(*it))
        return {};
    const auto [lo, hi] = std::minmax(it->from, it->to);
    const auto length = distance(lo, hi);
    const Point way = lo.x == hi.x ? Point{0, 1} : Point{1, 0};
    std::optional<Point> best;
    for (Coord at = kGrid; at < length; at += kGrid) {
        const Point p{lo.x + way.x * at, lo.y + way.y * at};
        if ((!best || std::abs(2 * at - length) < std::abs(2 * distance(lo, *best) - length)) &&
            std::ranges::none_of(page.lines, [&](const auto& other) { return other.id != id && onWire(other, p); }))
            best = p;
    }
    return best;
}

bool joinWires(Page& page, const QSet<QUuid>& ids) {
    if (ids.size() != 2)
        return false;
    auto it = ids.begin();
    auto a = std::ranges::find(page.lines, *it++, &Line::id),
         b = std::ranges::find(page.lines, *it, &Line::id);
    if (a == page.lines.end() || b == page.lines.end() || a->bus || b->bus)
        return false;
    if (b < a)
        std::swap(a, b);
    for (const auto p : {a->from, a->to}) {
        if (b->from != p && b->to != p)
            continue;
        const auto x = a->from == p ? a->to : a->from, y = b->from == p ? b->to : b->from;
        if (!onWire({{}, x, y}, p) || x == y)
            return false;
        for (const auto& other : std::as_const(page.lines))
            if (!ids.contains(other.id) && onWire(other, p))
                return false;
        a->from = x;
        a->to = y;
        page.lines.erase(b);
        return true;
    }
    return false;
}

// A name joins what crosses under it. On one wire it joins nothing, and a dot there would say so.
std::map<Point, QUuid> wireDots(const Page& page, const WireSpace& space) {
    std::map<Point, QUuid> dots;
    std::map<Point, int> degree;
    for (auto& j : page.junctions)
        dots[j.at] = j.id;
    for (const auto& l : pieces(page, space.pins, true)) {
        if (l.bus)
            continue;
        for (auto p : {l.from, l.to})
            if (++degree[p] + int(space.pins.contains(p) && !space.names.contains(p)) >= 3 && !dots.contains(p))
                dots[p] = l.id;
    }
    return dots;
}

Stretched stretchWires(Page& page, const Page& before, const PinsOf& pins, const WireSpace& space,
                       const QSet<QUuid>& ids, const Pose& by, std::optional<Point> grip,
                       const std::map<Point, Point>& pulled) {
    std::map<Point, Point> moved;
    std::set<Point> fixed;
    const auto track = [&](Point p, QUuid id) {
        if (ids.contains(id))
            moved[p] = by.apply(p);
        else
            fixed.insert(p);
    };
    for (const auto& s : before.symbols)
        for (const auto& pin : pins(s))
            track(s.pose.apply(pin.at), s.id);
    for (const auto& j : before.junctions)
        track(j.at, j.id);
    for (const auto& b : before.uses)
        for (const auto& p : b.pins)
            track(b.at + p.at, b.id);
    // A supply right on a pin that moves goes with it. On a wire it stays.
    for (int i = 0; i < before.supplies.size(); ++i) {
        const auto& s = before.supplies[i];
        if (!ids.contains(s.id) && moved.contains(s.pose.at) && !fixed.contains(s.pose.at))
            page.supplies[i].pose.at = moved.at(s.pose.at);
        else
            track(s.pose.at, s.id);
    }
    // A label goes with its wire or its pin. It only holds wires where it is what joins two that cross.
    auto held = terminals(before, pins);
    std::vector<int> riders;
    const LineIndex wires(before.lines, false);
    for (int i = 0; i < before.labels.size(); ++i) {
        const auto& l = before.labels[i];
        if (isBus(l.text))
            continue;
        int across = 0;
        wires.through(l.at, [&](int n) { across += before.lines[n].from != l.at && before.lines[n].to != l.at; });
        if (ids.contains(l.id) || across > 1) {
            track(l.at, l.id);
            held.insert(l.at);
        } else {
            riders.push_back(i);
        }
    }
    // "Not connected" stays on its pin.
    for (auto& mark : page.openMarks)
        if (const auto it = moved.find(mark.at); it != moved.end() && !ids.contains(mark.id) && !fixed.contains(mark.at))
            mark.at = it->second;

    std::set<Point> dragged; // points that go along with a line, not with a pin
    bool end = false;        // only the end of one wire is dragged
    const auto shifted = [&](const Line& l, Point p) {
        auto q = by.apply(p);
        if (grip && ids.size() == 1) { // sideways only
            if (l.from.x == l.to.x)
                q.y = p.y;
            if (l.from.y == l.to.y)
                q.x = p.x;
        }
        return q;
    };
    for (const auto& l : before.lines) {
        if (l.bus || !ids.contains(l.id))
            continue;
        if (grip && ids.size() == 1 && std::min(distance(*grip, l.from), distance(*grip, l.to)) < kGrid / 2) {
            const auto p = distance(*grip, l.from) < distance(*grip, l.to) ? l.from : l.to;
            end = true;
            dragged.insert(p);
            moved[p] = by.apply(p);
            continue;
        }
        for (const auto p : {l.from, l.to}) {
            dragged.insert(p);
            moved[p] = shifted(l, p);
        }
    }
    for (const auto& [p, q] : pulled)
        if (!fixed.contains(p) && moved.try_emplace(p, q).second)
            dragged.insert(p);
    if (moved.empty())
        return {};
    const auto target = [&](Point p) {
        const auto it = moved.find(p);
        return it == moved.end() ? p : it->second;
    };

    // What stands on a point that stays holds its wires there, and gets one to what has left.
    const auto place = [&](Point p) { return fixed.contains(p) ? p : target(p); };
    const auto joints = jointsOf(before, pins);
    std::vector<int> origin;
    const auto old = pieces(before, held, false, &origin);
    const auto net = [&](int i) { return joints.lines[origin[i]]; };
    for (int i = 0; i < old.size(); ++i) // what stands in the middle of a wire that is moved
        if (const auto& l = before.lines[origin[i]]; !end && !l.bus && ids.contains(l.id))
            for (const auto p : {old[i].from, old[i].to})
                if (dragged.insert(p).second)
                    moved.try_emplace(p, shifted(l, p));
    // The way each old piece goes now, for the labels on it.
    struct Way {
        std::vector<Point> path;
        bool rigid = false; // moved as it was
    };
    std::vector<Way> ways(1);
    std::vector<int> way(old.size()); // 0: where it was
    std::vector<std::pair<Line, int>> standing;
    QList<Line> lines;
    std::map<Point, std::vector<int>> ends;
    std::set<Point> stops;
    std::vector<char> done(old.size());
    for (int i = 0; i < old.size(); ++i) {
        const auto& l = old[i];
        const bool chosen = ids.contains(before.lines[origin[i]].id);
        if (l.bus) {
            lines.append(chosen ? Line{l.id, by.apply(l.from), by.apply(l.to), true} : l);
            done[i] = true;
        } else if (slanted(l) || (chosen && !end)) { // goes as it is
            const Line now{l.id, target(l.from), target(l.to)};
            if (now.from != now.to) {
                lines.append(now);
                standing.emplace_back(now, net(i));
            }
            if (now.from != l.from || now.to != l.to) {
                way[i] = int(ways.size());
                ways.push_back({{now.from, now.to}, now.from == by.apply(l.from) && now.to == by.apply(l.to)});
            }
            stops.insert({l.from, l.to});
            done[i] = true;
        } else {
            ends[l.from].push_back(i);
            ends[l.to].push_back(i);
        }
    }

    // From a point that moves through the bends to the next branch, or to what stands there. Leaving each old
    // corner behind would add a step on every drag.
    struct Run {
        std::vector<Point> path;
        int first;
        bool whole; // its other end goes the same way
        bool loose = false; // its other end is in the air, with a name on it
        std::vector<int> over{}; // old pieces
    };
    std::vector<Run> runs;
    std::set<Point> named;
    for (const int i : riders)
        named.insert(before.labels[i].at);
    for (const auto& [p, q] : moved) {
        if (p == q || !ends.contains(p))
            continue;
        for (const int first : ends.at(p)) {
            // What stands on a point that stays keeps its wires. The one whose end is dragged goes all the same.
            if (done[first] || (fixed.contains(p) && !(end && ids.contains(before.lines[origin[first]].id))))
                continue;
            Run run{{p}, first, false};
            for (int i = first; !done[i];) {
                done[i] = true;
                run.over.push_back(i);
                const auto& l = old[i];
                const auto at = l.from == run.path.back() ? l.to : l.from;
                run.path.push_back(at);
                const auto& next = ends.at(at);
                if (next.size() != 2 || fixed.contains(at) || moved.contains(at) || stops.contains(at))
                    break;
                i = next.front() == i ? next.back() : next.front();
            }
            const auto last = run.path.back();
            run.whole = q == by.apply(p) && !fixed.contains(last) && moved.contains(last) && target(last) == by.apply(last);
            run.loose = !run.whole && q == by.apply(p) && !dragged.contains(p) && !fixed.contains(last) && !moved.contains(last) &&
                        !stops.contains(last) && ends.at(last).size() == 1 && named.contains(last);
            runs.push_back(std::move(run));
        }
    }
    for (int i = 0; i < old.size(); ++i)
        if (!done[i]) {
            lines.append(old[i]);
            standing.emplace_back(old[i], net(i));
        }
    // Labels that go along are not in the way of their own wires.
    const LineIndex index(old, false);
    std::vector<int> under;
    auto free = space;
    for (const int i : riders) {
        const auto at = before.labels[i].at;
        under.push_back(index.at(at));
        if (!fixed.contains(at) && (moved.contains(at) || (under.back() >= 0 && done[under.back()])))
            free.pins.erase(at);
    }
    for (int i = 0; i < before.supplies.size(); ++i)
        if (page.supplies[i].pose != before.supplies[i].pose)
            free.pins.erase(before.supplies[i].pose.at);
    Room room(free);
    const Room bare(free);
    for (const auto& [line, of] : standing)
        room.add(line, of);
    const auto find = [&](Point a, Point b, int own, bool verticalFirst) {
        auto path = pathIn(room, a, b, own, verticalFirst);
        // Better through another wire than nowhere: what comes of it is looked at below.
        return path.empty() ? pathIn(bare, a, b, own, verticalFirst) : path;
    };
    const auto blocked = QObject::tr("There is no clear wire path. Leave room around the symbol.");
    std::ranges::stable_partition(runs, &Run::whole);
    for (const auto& run : runs) {
        const auto& was = run.path;
        const auto from = was.front(), q = target(from), e = place(was.back());
        const bool hangs = dragged.contains(from); // on a line
        std::vector<Point> path, along;
        for (const auto p : was)
            append(along, by.apply(p));
        for (const int i : run.over)
            way[i] = int(ways.size());
        // One that ends in the air goes along as a whole, if there is room.
        const bool rigid = run.whole || (run.loose && room.clear(along, net(run.first)) && room.corner(along.back(), net(run.first)) &&
                                         !free.pins.contains(along.back()));
        if (rigid) {
            path = along;
        } else if (q == e) {
            ways.push_back({{q}});
            continue; // what stood at its ends touches now
        } else if (hangs && !end) {
            append(path, q);
            for (size_t i = 0; i + 1 < was.size(); ++i)
                append(path, was[i]);
            append(path, e);
        } else if (was.size() > 2 || q.x == e.x || q.y == e.y) {
            auto points = was;
            const auto pull = [&](size_t at, size_t next, Point to) {
                if (points.size() > 2)
                    (points[at].y == points[next].y ? points[next].y : points[next].x) =
                        points[at].y == points[next].y ? to.y : to.x;
                points[at] = to;
            };
            pull(0, 1, q);
            pull(points.size() - 1, points.size() - 2, e);
            for (const auto p : points)
                append(path, p);
        }
        const bool square = std::ranges::adjacent_find(path, [](Point a, Point b) { return a.x != b.x && a.y != b.y; }) == path.end();
        const bool kept = square && room.clear(path, net(run.first));
        if (!kept)
            path = find(q, e, net(run.first), upright(old[run.first]) != hangs);
        if (path.empty())
            return {blocked};
        ways.push_back({path, rigid && kept});
        lay(lines, path, old[run.first].id);
        room.add(path, net(run.first));
    }
    for (const auto& [p, q] : moved) {
        if (!fixed.contains(p) || p == q)
            continue;
        const auto path = find(p, q, -1, false);
        if (path.empty())
            return {blocked};
        lay(lines, path);
        room.add(path, -1);
    }
    // Each label to the place on its wire that is nearest to where it was, but never where another wire crosses: a name there
    // would join the two.
    for (size_t n = 0; n < riders.size(); ++n) {
        auto& label = page.labels[riders[n]];
        const auto at = before.labels[riders[n]].at;
        const int piece = under[n];
        if (moved.contains(at)) {
            label.at = place(at);
            continue;
        }
        if (piece < 0 || way[piece] == 0)
            continue;
        const auto& [path, rigid] = ways[way[piece]];
        const auto wanted = rigid ? by.apply(at) : at;
        std::optional<Point> best;
        const auto test = [&](Point p) {
            if ((!best || distance(p, wanted) < distance(*best, wanted)) && room.corner(p, net(piece)))
                best = p;
        };
        for (size_t i = 0; i < path.size(); ++i) {
            test(path[i]);
            if (i == 0 || slanted({{}, path[i - 1], path[i]}))
                continue;
            const auto step = path[i].x > path[i - 1].x ? Point{kGrid, 0} : path[i].x < path[i - 1].x ? Point{-kGrid, 0}
                              : path[i].y > path[i - 1].y ? Point{0, kGrid} : Point{0, -kGrid};
            for (auto p = path[i - 1] + step; onWire({{}, path[i - 1], path[i]}, p); p = p + step)
                test(p);
        }
        label.at = best.value_or(path.front());
        if (rigid)
            label.turns = by.apply(Pose{{}, label.turns}).turns;
    }
    page.lines = std::move(lines);
    page.lines = pieces(page, {});
    const auto result = compare(before, joints, page, pins);
    if (result.cut)
        return {QObject::tr("That move would break a net. Choose another position.")};
    if (result.joined && !end)
        return {QObject::tr("That move would join two nets. Choose another position, or draw a wire between them.")};
    return {{}, result.met || result.joined};
}
} // namespace bl::electrical
