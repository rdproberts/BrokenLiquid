#include "board/Continuity.h"

#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>

namespace bl::board {

using planar::Area;
using planar::Bounds;
using planar::Ring;

namespace {

constexpr double kTouch = 0.5;             // nm: less than a gap can be in whole nanometres, more than doubles are off
constexpr Length kCornersApart = 1'000'000; // of the corners of an area that lines go to
constexpr unsigned kNowhere = 1u << 31;     // the layer of pads on a side that has no copper: nothing can join them

struct Edge {
    Point a, b;
};

// The distance between two straight pieces in nm. Seen from one of the ends, places have few enough digits for doubles.
double gapOf(const Edge& one, const Edge& other) {
    struct V {
        double x, y;
    };
    const auto from = [&](Point p) { return V{static_cast<double>(p.x - one.a.x), static_cast<double>(p.y - one.a.y)}; };
    const V b = from(one.b), c = from(other.a), d = from(other.b);
    const auto cross = [](V u, V v) { return u.x * v.y - u.y * v.x; };
    const V along{d.x - c.x, d.y - c.y};
    const double c1 = cross(b, c), d1 = cross(b, d), a2 = cross(along, {-c.x, -c.y}), b2 = cross(along, {b.x - c.x, b.y - c.y});
    if (((c1 < 0.0) != (d1 < 0.0)) && ((a2 < 0.0) != (b2 < 0.0)) && c1 != 0.0 && d1 != 0.0 && a2 != 0.0 && b2 != 0.0) {
        return 0.0;
    }
    const auto toPiece = [](V p, V s, V e) {
        const double x = e.x - s.x, y = e.y - s.y, squared = x * x + y * y;
        const double t = squared > 0.0 ? std::clamp(((p.x - s.x) * x + (p.y - s.y) * y) / squared, 0.0, 1.0) : 0.0;
        return std::hypot(p.x - s.x - t * x, p.y - s.y - t * y);
    };
    return std::min({toPiece({0, 0}, c, d), toPiece(b, c, d), toPiece(c, {0, 0}, b), toPiece(d, {0, 0}, b)});
}

bool meet(const Bounds& a, const Bounds& b) {
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y;
}
Bounds boundsOf(const Edge& e) {
    return {{std::min(e.a.x, e.b.x), std::min(e.a.y, e.b.y)}, {std::max(e.a.x, e.b.x), std::max(e.a.y, e.b.y)}};
}
Bounds grown(Bounds b, Length by) {
    b.low = b.low - Point{by, by};
    b.high = b.high + Point{by, by};
    return b;
}

// An outer ring with the holes in it: one connected piece of copper.
std::vector<std::vector<Ring>> piecesOf(const Area& area) {
    const auto sizeOf = [](const Ring& ring) { // twice the area, positive for material on the left
        double sum = 0.0;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const Point a = ring[i] - ring[0], b = ring[(i + 1) % ring.size()] - ring[0];
            sum += static_cast<double>(a.x) * static_cast<double>(b.y) - static_cast<double>(a.y) * static_cast<double>(b.x);
        }
        return sum;
    };
    struct Outer {
        Area shape;
        double size;
    };
    std::vector<Outer> outers;
    std::vector<std::vector<Ring>> pieces;
    std::vector<const Ring*> holes;
    for (const Ring& ring : area.rings()) {
        if (const double size = sizeOf(ring); size > 0.0) {
            outers.push_back({Area(ring), size});
            pieces.push_back({ring});
        } else {
            holes.push_back(&ring);
        }
    }
    for (const Ring* hole : holes) {
        std::size_t best = outers.size(); // the smallest round it
        for (std::size_t i = 0; i < outers.size(); ++i) {
            if ((best == outers.size() || outers[i].size < outers[best].size) &&
                std::ranges::all_of(*hole, [&](Point p) { return outers[i].shape.contains(p); })) {
                best = i;
            }
        }
        if (best < pieces.size()) {
            pieces[best].push_back(*hole);
        }
    }
    return pieces;
}

// Finds the nearest place of another group. Each part of the tree knows whether all in it is of one group.
class Nearest {
public:
    struct Found {
        Length squared = std::numeric_limits<Length>::max();
        int one = 0, other = 0; // the smaller number first: equally short lines have an order
        auto operator<=>(const Found&) const = default;
    };

    explicit Nearest(const std::vector<Point>& places) : m_places(places), m_order(places.size()) {
        std::iota(m_order.begin(), m_order.end(), 0);
        build(0, static_cast<int>(places.size()));
    }
    void setGroups(const std::vector<int>& groups) {
        m_groups = &groups;
        for (std::size_t i = m_nodes.size(); i-- > 0;) {
            Node& n = m_nodes[i];
            if (n.right > 0) {
                const int a = m_nodes[i + 1].group, b = m_nodes[static_cast<std::size_t>(n.right)].group;
                n.group = a == b ? a : -1;
            } else {
                n.group = groups[at(n.first)];
                for (int k = n.first + 1; k < n.last && n.group >= 0; ++k) {
                    n.group = groups[at(k)] == n.group ? n.group : -1;
                }
            }
        }
    }
    void look(int from, Found& best) const { look(0, from, (*m_groups)[static_cast<std::size_t>(from)], best); }

private:
    struct Node {
        Bounds box;
        int first = 0, last = 0, right = 0; // right: 0 for a leaf; the left one is the next
        int group = -1;
    };
    std::size_t at(int i) const { return static_cast<std::size_t>(m_order[static_cast<std::size_t>(i)]); }

    int build(int first, int last) {
        const auto self = static_cast<int>(m_nodes.size());
        Node node{{}, first, last};
        for (int i = first; i < last; ++i) {
            node.box.add(m_places[at(i)]);
        }
        m_nodes.push_back(node);
        if (last - first > 8) {
            const bool wide = node.box.high.x - node.box.low.x >= node.box.high.y - node.box.low.y;
            const int middle = (first + last) / 2;
            std::nth_element(m_order.begin() + first, m_order.begin() + middle, m_order.begin() + last, [&](int a, int b) {
                const Point p = m_places[static_cast<std::size_t>(a)], q = m_places[static_cast<std::size_t>(b)];
                return wide ? p.x < q.x : p.y < q.y;
            });
            build(first, middle);
            const int right = build(middle, last);
            m_nodes[static_cast<std::size_t>(self)].right = right;
        }
        return self;
    }
    static Length squared(Point d) { return d.x * d.x + d.y * d.y; } // up to 8e18
    static Length toBox(Point p, const Bounds& b) {
        return squared({std::max<Length>({b.low.x - p.x, 0, p.x - b.high.x}), std::max<Length>({b.low.y - p.y, 0, p.y - b.high.y})});
    }
    void look(int index, int from, int group, Found& best) const {
        const Node& n = m_nodes[static_cast<std::size_t>(index)];
        const Point p = m_places[static_cast<std::size_t>(from)];
        if (n.group == group || toBox(p, n.box) > best.squared) {
            return;
        }
        if (n.right == 0) {
            for (int i = n.first; i < n.last; ++i) {
                const int to = static_cast<int>(at(i));
                if ((*m_groups)[static_cast<std::size_t>(to)] != group) {
                    best = std::min(best, Found{squared(m_places[static_cast<std::size_t>(to)] - p), std::min(from, to), std::max(from, to)});
                }
            }
            return;
        }
        const bool rightFirst = toBox(p, m_nodes[static_cast<std::size_t>(n.right)].box) < toBox(p, m_nodes[static_cast<std::size_t>(index) + 1].box);
        look(rightFirst ? n.right : index + 1, from, group, best);
        look(rightFirst ? index + 1 : n.right, from, group, best);
    }

    const std::vector<Point>& m_places;
    const std::vector<int>* m_groups = nullptr;
    std::vector<int> m_order;
    std::vector<Node> m_nodes;
};

int rootOf(std::vector<int>& up, int i) {
    while (up[static_cast<std::size_t>(i)] != i) {
        auto& next = up[static_cast<std::size_t>(i)];
        i = next = up[static_cast<std::size_t>(next)];
    }
    return i;
}

} // namespace

// A piece of copper with its shape: a line of some width, or rings.
struct Continuity::Copper {
    Piece piece;
    unsigned layers = 0; // a bit for each it is on, from the top; 0: this place is free
    Bounds box;
    Edge line;               // of a straight track; for a via, both ends are the same
    std::vector<Point> path; // of an arc, instead of the line
    std::vector<Ring> rings; // of pads and areas, instead of both
    double half = 0.0;       // the line's width
    std::vector<int> touching;

    template <class F> void eachEdge(F&& f) const {
        if (!rings.empty()) {
            for (const Ring& ring : rings) {
                for (std::size_t i = 0; i < ring.size(); ++i) {
                    f(Edge{ring[i], ring[i + 1 == ring.size() ? 0 : i + 1]});
                }
            }
        } else if (!path.empty()) {
            for (std::size_t i = 1; i < path.size(); ++i) {
                f(Edge{path[i - 1], path[i]});
            }
        } else {
            f(line);
        }
    }
    Point first() const { return rings.empty() ? line.a : rings[0][0]; }
    bool covers(Point p) const { // by rings; on the edge it may say either
        bool in = false;
        for (const Ring& ring : rings) {
            for (std::size_t i = 0, k = ring.size() - 1; i < ring.size(); k = i++) {
                const Point a = ring[i], b = ring[k];
                if ((a.y > p.y) != (b.y > p.y)) {
                    const double x = static_cast<double>(b.x - a.x) * (static_cast<double>(p.y - a.y) / static_cast<double>(b.y - a.y));
                    in ^= static_cast<double>(p.x - a.x) < x;
                }
            }
        }
        return in;
    }
    bool touches(const Copper& o) const {
        if ((layers & o.layers & ~kNowhere) == 0 || !meet(box, o.box)) {
            return false;
        }
        const double reach = half + o.half + kTouch;
        static thread_local std::vector<Edge> near;
        near.clear();
        const Bounds room = grown(o.box, 1), own = grown(box, 1);
        eachEdge([&](const Edge& e) {
            if (meet(grown(boundsOf(e), static_cast<Length>(half)), room)) {
                near.push_back(e);
            }
        });
        bool touch = false;
        o.eachEdge([&](const Edge& e) {
            if (!touch && meet(grown(boundsOf(e), static_cast<Length>(o.half)), own)) {
                touch = std::ranges::any_of(near, [&](const Edge& mine) { return gapOf(mine, e) <= reach; });
            }
        });
        return touch || (!rings.empty() && covers(o.first())) || (!o.rings.empty() && o.covers(first()));
    }
};

struct Continuity::NetState {
    std::vector<Copper> copper;
    std::vector<int> free;
    std::vector<OpenLine> open;

    void remove(const QSet<QUuid>& ids) {
        for (std::size_t i = 0; i < copper.size(); ++i) {
            Copper& c = copper[i];
            if (c.layers != 0 && ids.contains(c.piece.id)) {
                for (int other : c.touching) {
                    std::erase(copper[static_cast<std::size_t>(other)].touching, static_cast<int>(i));
                }
                c = {};
                free.push_back(static_cast<int>(i));
            }
        }
    }
    void add(std::vector<Copper> fresh) {
        std::vector<char> isNew(copper.size() + fresh.size(), 0);
        std::vector<int> added;
        for (Copper& c : fresh) {
            int at = static_cast<int>(copper.size());
            if (free.empty()) {
                copper.push_back(std::move(c));
            } else {
                at = free.back();
                free.pop_back();
                copper[static_cast<std::size_t>(at)] = std::move(c);
            }
            isNew[static_cast<std::size_t>(at)] = 1;
            added.push_back(at);
        }
        const auto look = [&](int a, int b) {
            Copper &one = copper[static_cast<std::size_t>(a)], &other = copper[static_cast<std::size_t>(b)];
            if (one.touches(other)) {
                one.touching.push_back(b);
                other.touching.push_back(a);
            }
        };
        if (added.size() <= 8) {
            for (int a : added) {
                for (int b = 0; b < static_cast<int>(copper.size()); ++b) {
                    if (copper[static_cast<std::size_t>(b)].layers != 0 && b != a && (!isNew[static_cast<std::size_t>(b)] || a < b)) {
                        look(a, b);
                    }
                }
            }
            return;
        }
        std::vector<int> order; // from left to right
        for (int i = 0; i < static_cast<int>(copper.size()); ++i) {
            if (copper[static_cast<std::size_t>(i)].layers != 0) {
                order.push_back(i);
            }
        }
        const auto box = [&](int i) -> const Bounds& { return copper[static_cast<std::size_t>(i)].box; };
        std::ranges::sort(order, {}, [&](int i) { return std::pair(box(i).low.x, i); });
        for (std::size_t i = 0; i < order.size(); ++i) {
            for (std::size_t k = i + 1; k < order.size() && box(order[k]).low.x <= box(order[i]).high.x; ++k) {
                if (isNew[static_cast<std::size_t>(order[i])] || isNew[static_cast<std::size_t>(order[k])]) {
                    look(order[i], order[k]);
                }
            }
        }
    }

    void findOpen(const QUuid& net) {
        open.clear();
        std::vector<int> group(copper.size(), -1); // of what hangs together
        std::vector<char> hasPad;
        std::vector<int> stack;
        int padded = 0;
        for (std::size_t i = 0; i < copper.size(); ++i) {
            if (copper[i].layers == 0 || group[i] >= 0) {
                continue;
            }
            const int number = static_cast<int>(hasPad.size());
            hasPad.push_back(0);
            group[i] = number;
            stack.push_back(static_cast<int>(i));
            while (!stack.empty()) {
                const Copper& c = copper[static_cast<std::size_t>(stack.back())];
                stack.pop_back();
                hasPad.back() |= c.piece.kind == Piece::Kind::Pad;
                for (int next : c.touching) {
                    if (group[static_cast<std::size_t>(next)] < 0) {
                        group[static_cast<std::size_t>(next)] = number;
                        stack.push_back(next);
                    }
                }
            }
            padded += hasPad.back();
        }
        if (padded < 2) {
            return;
        }

        // Where lines may end, in an order that does not depend on what was added when.
        std::vector<int> order;
        for (int i = 0; i < static_cast<int>(copper.size()); ++i) {
            if (copper[static_cast<std::size_t>(i)].layers != 0) {
                order.push_back(i);
            }
        }
        std::ranges::sort(order, [&](int a, int b) {
            const Copper &x = copper[static_cast<std::size_t>(a)], &y = copper[static_cast<std::size_t>(b)];
            return std::pair(x.piece, x.layers) < std::pair(y.piece, y.layers);
        });
        std::vector<Point> places;
        std::vector<int> owner;
        const auto put = [&](Point p, int i) {
            places.push_back(p);
            owner.push_back(i);
        };
        for (int i : order) {
            const Copper& c = copper[static_cast<std::size_t>(i)];
            if (c.piece.kind == Piece::Kind::Area) {
                Point last{std::numeric_limits<Length>::max() / 4, 0};
                for (const Point p : c.rings[0]) {
                    if (std::max(std::abs(p.x - last.x), std::abs(p.y - last.y)) >= kCornersApart) {
                        put(last = p, i);
                    }
                }
            } else {
                put(c.line.a, i);
                if (c.line.b != c.line.a) {
                    put(c.line.b, i);
                }
            }
        }

        // The shortest line from each group to another one, all at once, until there is one group. The shortest line that leaves
        // a group is always part of the answer.
        const int groups = static_cast<int>(hasPad.size());
        std::vector<int> up(static_cast<std::size_t>(groups)), of(places.size());
        std::iota(up.begin(), up.end(), 0);
        std::vector<Nearest::Found> lines, best;
        Nearest nearest(places);
        for (int left = groups; left > 1;) {
            for (std::size_t i = 0; i < places.size(); ++i) {
                of[i] = rootOf(up, group[static_cast<std::size_t>(owner[i])]);
            }
            nearest.setGroups(of);
            best.assign(static_cast<std::size_t>(groups), {});
            for (std::size_t i = 0; i < places.size(); ++i) {
                nearest.look(static_cast<int>(i), best[static_cast<std::size_t>(of[i])]);
            }
            for (const Nearest::Found& f : best) {
                if (f == Nearest::Found{}) {
                    continue;
                }
                const int a = rootOf(up, of[static_cast<std::size_t>(f.one)]), b = rootOf(up, of[static_cast<std::size_t>(f.other)]);
                if (a != b) {
                    up[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
                    lines.push_back(f);
                    --left;
                }
            }
        }

        // Lines to copper without a pad that lead no further are not needed.
        const auto groupAt = [&](int place) { return static_cast<std::size_t>(group[static_cast<std::size_t>(owner[static_cast<std::size_t>(place)])]); };
        std::vector<int> ends(static_cast<std::size_t>(groups), 0);
        for (const auto& f : lines) {
            ++ends[groupAt(f.one)];
            ++ends[groupAt(f.other)];
        }
        const auto idle = [&](int place) { return !hasPad[groupAt(place)] && ends[groupAt(place)] == 1; };
        for (bool again = true; again;) {
            again = std::erase_if(lines, [&](const Nearest::Found& f) {
                        if (!idle(f.one) && !idle(f.other)) {
                            return false;
                        }
                        --ends[groupAt(f.one)];
                        --ends[groupAt(f.other)];
                        return true;
                    }) > 0;
        }
        std::ranges::sort(lines);
        for (const auto& f : lines) {
            const auto one = static_cast<std::size_t>(f.one), other = static_cast<std::size_t>(f.other);
            open.push_back({net, places[one], places[other], copper[static_cast<std::size_t>(owner[one])].piece,
                            copper[static_cast<std::size_t>(owner[other])].piece});
        }
    }
};

struct Continuity::State {
    Parts parts; // with the design as it was last
    bool made = false;
    QHash<QUuid, Area> filled;
    std::map<QUuid, NetState> nets;

    const Layout& layout() const { return parts.design().layout; }

    unsigned bitOf(Layer layer) const {
        const int index = copperIndex(layout().stack, layer);
        return index < 0 ? 0u : 1u << index;
    }
    unsigned allLayers() const { return (1u << layout().stack.copper.size()) - 1u; }

    using Fresh = std::map<QUuid, std::vector<Copper>>;

    void padsOf(const Placement& placement, Fresh& fresh) const {
        for (const PlacedPad& placed : parts.pads(placement)) {
            const Pad& pad = placed.pad;
            if (placed.net.isNull()) {
                continue;
            }
            Copper c;
            c.piece = {Piece::Kind::Pad, placement.id, placed.index};
            c.line = {pad.at, pad.at};
            const bool round = pad.shape == PadShape::Circle && (!pad.hole || pad.hole->plated) && pad.size.x > 0;
            if (round) {
                c.half = static_cast<double>(pad.size.x) / 2.0;
                c.box = grown({pad.at, pad.at}, (pad.size.x + 1) / 2);
            } else try {
                c.rings = board::copperOf(pad).rings();
                c.box = Bounds();
                for (const Ring& ring : c.rings) {
                    for (Point p : ring) {
                        c.box.add(p);
                    }
                }
            } catch (const std::exception&) { // outside where there can be copper
                c.rings.clear();
            }
            if (c.rings.empty() && !round) {
                continue;
            }
            if (!pad.hole) {
                const unsigned bit = bitOf({LayerKind::Copper, pad.bottom});
                c.layers = bit != 0 ? bit : kNowhere;
            } else if (pad.hole->plated) {
                c.layers = allLayers();
            } else { // copper on every layer that nothing joins
                for (unsigned bit = 1u; bit <= allLayers(); bit <<= 1) {
                    c.layers = bit;
                    fresh[placed.net].push_back(c);
                }
                continue;
            }
            fresh[placed.net].push_back(std::move(c));
        }
    }
    void trackOf(const Track& t, Fresh& fresh) const {
        Copper c;
        c.piece = {Piece::Kind::Track, t.id};
        c.layers = bitOf(t.layer);
        if (t.net.isNull() || c.layers == 0) {
            return;
        }
        c.line = {t.from, t.to};
        c.half = static_cast<double>(t.width) / 2.0;
        c.box = {};
        if (t.over) {
            c.path = along(t);
            for (Point p : c.path) {
                c.box.add(p);
            }
        } else {
            c.box.add(t.from);
            c.box.add(t.to);
        }
        c.box = grown(c.box, (t.width + 1) / 2);
        fresh[t.net].push_back(std::move(c));
    }
    void viaOf(const Via& v, Fresh& fresh) const {
        if (v.net.isNull()) {
            return;
        }
        Copper c;
        c.piece = {Piece::Kind::Via, v.id};
        c.layers = allLayers();
        c.line = {v.at, v.at};
        c.half = static_cast<double>(v.size) / 2.0;
        c.box = grown({v.at, v.at}, (v.size + 1) / 2);
        fresh[v.net].push_back(std::move(c));
    }
    void areaOf(const CopperArea& a, Fresh& fresh) const {
        const auto it = filled.constFind(a.id);
        const unsigned layer = bitOf(a.layer);
        if (it == filled.cend() || a.net.isNull() || layer == 0) {
            return;
        }
        int index = 0;
        for (std::vector<Ring>& rings : piecesOf(*it)) {
            Copper c;
            c.piece = {Piece::Kind::Area, a.id, index++};
            c.layers = layer;
            c.rings = std::move(rings);
            c.box = {};
            for (Point p : c.rings[0]) {
                c.box.add(p);
            }
            c.line = {c.rings[0][0], c.rings[0][0]};
            fresh[a.net].push_back(std::move(c));
        }
    }

    // Takes out what is gone, puts in what is new, and looks at these nets again.
    std::vector<QUuid> renew(const QHash<QUuid, QSet<QUuid>>& gone, Fresh fresh) {
        QSet<QUuid> touched;
        for (auto it = gone.cbegin(); it != gone.cend(); ++it) {
            touched.insert(it.key());
            if (const auto net = nets.find(it.key()); net != nets.end()) {
                net->second.remove(it.value());
            }
        }
        for (auto& [net, copper] : fresh) {
            touched.insert(net);
            nets[net].add(std::move(copper));
        }
        std::vector<QUuid> all(touched.cbegin(), touched.cend());
        std::ranges::sort(all);
        for (const QUuid& id : all) {
            const auto net = nets.find(id);
            if (net == nets.end()) {
                continue;
            }
            if (net->second.free.size() == net->second.copper.size()) {
                nets.erase(net);
            } else {
                net->second.findOpen(id);
            }
        }
        return all;
    }
};

Continuity::Continuity() : m(std::make_unique<State>()) {}
Continuity::~Continuity() = default;
Continuity::Continuity(Continuity&&) noexcept = default;
Continuity& Continuity::operator=(Continuity&&) noexcept = default;

std::vector<QUuid> Continuity::follow(const Design& now) {
    LayoutChange change;
    const bool all = !m->made || !(m->layout().stack == now.layout.stack);
    std::vector<QUuid> before;
    if (all) {
        for (const auto& [net, state] : m->nets) {
            before.push_back(net);
        }
        m->nets.clear();
        m->made = true;
        const auto list = [](const auto& items, std::vector<QUuid>& ids) {
            for (const auto& item : items) {
                ids.push_back(item.id);
            }
        };
        list(now.layout.placements, change.placements);
        list(now.layout.tracks, change.tracks);
        list(now.layout.vias, change.vias);
        list(now.layout.areas, change.areas);
    } else {
        change = changesBetween(m->parts.design(), now);
    }

    QHash<QUuid, QSet<QUuid>> gone; // by net
    if (!all) {
        const Layout& was = m->layout();
        for (const QUuid& id : change.placements) {
            if (const Placement* p = was.placements.find(id)) {
                for (const PlacedPad& pad : m->parts.pads(*p)) {
                    if (!pad.net.isNull()) {
                        gone[pad.net].insert(id);
                    }
                }
            }
        }
        const auto take = [&](const auto& items, const std::vector<QUuid>& ids) {
            for (const QUuid& id : ids) {
                if (const auto* item = items.find(id); item && !item->net.isNull()) {
                    gone[item->net].insert(id);
                }
            }
        };
        take(was.tracks, change.tracks);
        take(was.vias, change.vias);
        take(was.areas, change.areas);
    }

    m->parts.follow(now);
    for (const QUuid& id : change.areas) {
        if (!now.layout.areas.contains(id)) {
            m->filled.remove(id);
        }
    }
    State::Fresh fresh;
    const auto put = [&](const auto& items, const std::vector<QUuid>& ids, auto&& make) {
        for (const QUuid& id : ids) {
            if (const auto* item = items.find(id)) {
                make(*item);
            }
        }
    };
    put(now.layout.placements, change.placements, [&](const Placement& p) { m->padsOf(p, fresh); });
    put(now.layout.tracks, change.tracks, [&](const Track& t) { m->trackOf(t, fresh); });
    put(now.layout.vias, change.vias, [&](const Via& v) { m->viaOf(v, fresh); });
    put(now.layout.areas, change.areas, [&](const CopperArea& a) { m->areaOf(a, fresh); });
    std::vector<QUuid> touched = m->renew(gone, std::move(fresh));
    if (!before.empty()) {
        std::vector<QUuid> both;
        std::ranges::set_union(before, touched, std::back_inserter(both));
        return both;
    }
    return touched;
}

void Continuity::setCopper(const QUuid& area, const Area& copper) {
    const CopperArea* a = m->layout().areas.find(area);
    if (!a) {
        return;
    }
    m->filled.insert(area, copper);
    State::Fresh fresh;
    m->areaOf(*a, fresh);
    m->renew({{a->net, {area}}}, std::move(fresh));
}

std::vector<OpenLine> Continuity::open() const {
    std::vector<OpenLine> all;
    for (const auto& [net, state] : m->nets) {
        all.insert(all.end(), state.open.begin(), state.open.end());
    }
    return all;
}

std::span<const OpenLine> Continuity::open(const QUuid& net) const {
    const auto it = m->nets.find(net);
    return it == m->nets.end() ? std::span<const OpenLine>() : std::span<const OpenLine>(it->second.open);
}

std::vector<Piece> Continuity::joined(const Piece& piece) const {
    std::vector<Piece> all;
    for (const auto& [net, state] : m->nets) {
        std::vector<char> seen(state.copper.size(), 0);
        std::vector<std::size_t> stack;
        for (std::size_t i = 0; i < state.copper.size(); ++i) {
            if (state.copper[i].layers != 0 && state.copper[i].piece == piece) {
                seen[i] = 1;
                stack.push_back(i);
            }
        }
        if (stack.empty()) {
            continue;
        }
        while (!stack.empty()) {
            const Copper& c = state.copper[stack.back()];
            stack.pop_back();
            all.push_back(c.piece);
            for (int next : c.touching) {
                if (!seen[static_cast<std::size_t>(next)]) {
                    seen[static_cast<std::size_t>(next)] = 1;
                    stack.push_back(static_cast<std::size_t>(next));
                }
            }
        }
        std::ranges::sort(all);
        all.erase(std::ranges::unique(all).begin(), all.end());
        return all;
    }
    return all;
}

} // namespace bl::board
