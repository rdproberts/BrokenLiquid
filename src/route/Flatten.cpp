#include "route/Flatten.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <tuple>

namespace bl::route::flat {
namespace {

constexpr double pi = std::numbers::pi;
constexpr double eps = 1e-8;

// Each step places one node from a node already placed. A loop adds two
// half-length steps, each ending in a cut mark instead of another node.
struct Step {
    std::string id;
    const Segment* edge = nullptr;
    int parent = -1;
    bool reverse = false, cut = false, trunk = false;
    const Arrangement* held = nullptr;

    const std::string& from() const { return reverse ? edge->to : edge->from; }
    const std::string& to() const { return reverse ? edge->from : edge->to; }
    Direction out() const { return (reverse ? edge->end : edge->start).normalized(); }
    Direction in() const { return -(reverse ? edge->start : edge->end).normalized(); }
};

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

std::vector<Step> plan(const Harness& g, const Options& options, const std::string& root) {
    for (const auto& [name, node] : g.nodes) {
        require(!name.empty() && node.size.allFinite() && node.size.minCoeff() >= 0, "Invalid node name or size.");
    }
    require(g.nodes.contains(root), "Missing trunk root.");
    std::map<std::string, int> placed{{root, 0}};
    std::vector<Step> todo, result(1);
    for (const auto& [id, edge] : g.segments) {
        require(!id.empty() && g.nodes.contains(edge.from) && g.nodes.contains(edge.to) && edge.from != edge.to,
                "Check the segment id and both ends.");
        require(edge.length > 0 && std::isfinite(edge.length) && edge.diameter >= 0 && std::isfinite(edge.diameter) &&
                    edge.start.allFinite() && edge.end.allFinite() && edge.start.norm() > eps && edge.end.norm() > eps,
                "Check each segment length, diameter and direction.");
        Step step{id, &edge};
        if (auto it = options.saved.find(id); it != options.saved.end()) {
            step.held = &it->second;
            const auto& a = it->second;
            require(std::isfinite(a.angle) && (!a.other || std::isfinite(*a.other)) &&
                        (!a.bend || (!a.other && a.bend->fraction > 0 && a.bend->fraction < 1 &&
                                     std::abs(a.bend->turn) < pi)),
                    "Check the saved angle or bend.");
        }
        todo.push_back(step);
    }
    // Lay the trunk first. Then take saved branches before any new one.
    // Within a level use stable ids so a change of length cannot change the cut.
    while (placed.size() < g.nodes.size()) {
        const size_t i = placed.size();
        const bool trunk = i < g.trunk.size();
        auto best = todo.end();
        for (auto it = todo.begin(); it != todo.end(); ++it) {
            const auto a = placed.find(it->edge->from), b = placed.find(it->edge->to);
            if ((a == placed.end()) == (b == placed.end())) continue;
            it->reverse = b != placed.end();
            it->parent = (it->reverse ? b : a)->second;
            if (trunk && (it->from() != g.trunk[i - 1] || it->to() != g.trunk[i])) continue;
            const auto priority = [](const Step& s) {
                return std::tuple(s.held && s.held->other ? 2 : s.held ? 0 : 1, s.parent);
            };
            if (best == todo.end() || priority(*it) < priority(*best)) best = it;
        }
        require(best != todo.end(), "Check that the trunk is a path and all nodes are connected.");
        best->trunk = trunk;
        placed.emplace(best->to(), int(result.size()));
        result.push_back(*best);
        todo.erase(best);
    }
    require(g.trunk.size() <= placed.size(), "Repeated node on the trunk.");
    for (auto& step : todo) {
        step.cut = true;
        for (bool reverse : {false, true}) {
            step.reverse = reverse;
            step.parent = placed.at(step.from());
            result.push_back(step);
        }
    }
    return result;
}

struct Box {
    Point low, high;

    Box around(double r) const { return {low.array() - r, high.array() + r}; }
    Box with(const Box& b) const { return {low.cwiseMin(b.low), high.cwiseMax(b.high)}; }
    bool meets(const Box& b) const {
        return (low.array() <= b.high.array()).all() && (high.array() >= b.low.array()).all();
    }
};

struct Leg {
    Point a, b;
    Box box;
    double radius;
    int start, end;
};

// Clip the line parameter to the interval covered on both axes.
bool hits(const Leg& l, const Box& box) {
    double low = 0, high = 1;
    for (int axis = 0; axis < 2; ++axis) {
        const double d = l.b[axis] - l.a[axis];
        if (std::abs(d) < eps) {
            if (l.a[axis] < box.low[axis] || l.a[axis] > box.high[axis]) return false;
        } else {
            double a = (box.low[axis] - l.a[axis]) / d, b = (box.high[axis] - l.a[axis]) / d;
            low = std::max(low, std::min(a, b));
            high = std::min(high, std::max(a, b));
        }
    }
    return low <= high;
}

double distance(const Leg& l, const Point& p) {
    const Point d = l.b - l.a;
    return (p - l.a - d * std::clamp((p - l.a).dot(d) / d.squaredNorm(), 0., 1.)).norm();
}

double side(const Leg& l, const Point& p) {
    const Point u = l.b - l.a, v = p - l.a;
    return u.x() * v.y() - u.y() * v.x();
}

bool cross(const Leg& a, const Leg& b, double gap) {
    if (!a.box.around(gap).meets(b.box)) return false;
    if (a.start == b.start || a.start == b.end) {
        // At a junction the sleeves meet. Require the two arms to separate.
        const Point u = (a.b - a.a).normalized();
        const Point v = ((a.start == b.start ? b.b : b.a) - a.a).normalized();
        return u.dot(v) > std::cos(pi / 9) + eps;
    }
    if (side(a, b.a) * side(a, b.b) < 0 && side(b, a.a) * side(b, a.b) < 0) return true;
    const double sum = a.radius + b.radius + gap;
    return std::min({distance(a, b.a), distance(a, b.b), distance(b, a.a), distance(b, a.b)}) <= sum;
}

struct Placed {
    Point point;
    double angle = 0; // arrival
    double departure = 0;
    Box node, bounds;
    std::array<Leg, 2> legs;
    int count = 0;

    void add(Point a, Point b, double radius, int from, int to) {
        Box box{a.cwiseMin(b), a.cwiseMax(b)};
        legs[count++] = {a, b, box.around(radius), radius, from, to};
    }
};

bool clash(const Placed& a, const Placed& b, int j, double gap) {
    if (!a.bounds.around(gap).meets(b.bounds)) return false;
    if (a.node.around(gap).meets(b.node)) return true;
    for (int m = 0; m < a.count; ++m) {
        const Leg& line = a.legs[m];
        if (line.start != j && hits(line, b.node.around(line.radius + gap))) return true;
        for (int n = 0; n < b.count; ++n) {
            if (cross(line, b.legs[n], gap)) return true;
        }
    }
    for (int n = 0; n < b.count; ++n) {
        if (hits(b.legs[n], a.node.around(b.legs[n].radius + gap))) return true;
    }
    return false;
}

Point unit(double a) { return {std::cos(a), std::sin(a)}; }

struct Search {
    const Harness& graph;
    const Options& options;
    const std::vector<Step>& steps;
    std::vector<Placed> placed;
    std::vector<double> lengths;
    int attempts = 0;

    double preference(const Step& s) const {
        if (s.held) {
            if (s.cut) return s.reverse ? s.held->other.value_or(s.held->angle + pi) : s.held->angle;
            return s.held->angle + (s.reverse ? pi + (s.held->bend ? s.held->bend->turn : 0.) : 0.);
        }
        const Direction d = s.out();
        if (!s.parent) return s.trunk ? 0 : std::atan2(d.y(), d.x());
        const Direction before = steps[s.parent].in();
        const Direction normal = before.cross(d);
        Eigen::Index axis;
        normal.cwiseAbs().maxCoeff(&axis);
        const double turn = std::atan2(normal.norm(), before.dot(d));
        return placed[s.parent].angle + std::copysign(turn, normal[axis]);
    }

    void lay(int i, double angle) {
        const auto& s = steps[i];
        const double radius = s.edge->diameter / 2;
        const double length = lengths[i];
        const Point start = placed[s.parent].point;
        auto& p = placed[i];
        p.count = 0;
        p.departure = p.angle = angle;
        p.point = start + length * unit(angle);
        if (!s.cut && s.held && s.held->bend) {
            const auto& bend = *s.held->bend;
            const double first = s.reverse ? 1 - bend.fraction : bend.fraction;
            const Point elbow = start + first * length * unit(angle);
            p.angle += s.reverse ? -bend.turn : bend.turn;
            p.point = elbow + (1 - first) * length * unit(p.angle);
            p.add(start, elbow, radius, s.parent, -i);
            p.add(elbow, p.point, radius, -i, i);
        } else {
            p.add(start, p.point, radius, s.parent, i);
        }
        Point half = s.cut ? Point::Constant(radius + options.gap) : Point(graph.nodes.at(s.to()).size / 2);
        p.node = {p.point - half, p.point + half};
        p.bounds = p.node;
        for (int k = 0; k < p.count; ++k) p.bounds = p.bounds.with(p.legs[k].box);
    }

    // Return the deepest earlier choice involved in a conflict. An unrelated
    // branch cannot help, so skip its alternatives on the way back.
    int place(int i, const Box& extent) {
        if (i == int(steps.size())) return -1;
        const Step& s = steps[i];
        const double wanted = preference(s);
        int conflict = s.parent;
        constexpr int divisions = 36;
        for (int k = 0; k < (s.held ? 1 : divisions); ++k) {
            if (++attempts > 80000) return 0;
            const int offset = ((k + 1) / 2) * (k % 2 ? 1 : -1);
            lay(i, wanted + offset * (2 * pi / divisions));
            const auto& p = placed[i];
            if (p.count == 2 && (hits(p.legs[1], placed[s.parent].node.around(p.legs[1].radius + options.gap)) ||
                                 hits(p.legs[0], p.node.around(p.legs[0].radius + options.gap)))) continue;
            const Box next = extent.with(p.bounds);
            if (options.page && ((next.high - next.low).array() > options.page->array() + eps).any()) {
                conflict = i - 1;
                continue;
            }
            int hit = 0;
            while (hit < i && !clash(p, placed[hit], hit, options.gap)) ++hit;
            if (hit != i) {
                conflict = std::max(conflict, hit);
                continue;
            }
            const int earlier = place(i + 1, next);
            if (earlier < i) return earlier;
        }
        return conflict;
    }

    Layout result(const std::string& root) const {
        Layout out;
        out.positions[root] = placed.front().point;
        Box extent = placed.front().bounds;
        for (size_t i = 1; i < steps.size(); ++i) {
            const auto& s = steps[i];
            const auto& p = placed[i];
            extent = extent.with(p.bounds);
            auto& a = out.arrangement[s.id];
            Stroke line{s.id, s.from(), s.cut ? "" : s.to(), {placed[s.parent].point}, s.edge->length / (s.cut ? 2 : 1)};
            for (int j = 0; j < p.count; ++j) line.points.push_back(p.legs[j].b);
            if (s.cut) {
                if (s.reverse) a.other = p.departure;
                else a.angle = p.departure;
            } else {
                out.positions[s.to()] = p.point;
                if (s.held) a = *s.held;
                else a.angle = p.departure - (s.reverse ? pi : 0.);
            }
            out.lines.push_back(std::move(line));
        }
        out.low = extent.low;
        out.high = extent.high;
        return out;
    }
};

} // namespace

Layout flatten(const Harness& graph, const Options& options) {
    require(!graph.nodes.empty() && std::isfinite(options.gap) && options.gap >= 0, "Check the graph and gap.");
    require(!options.page || (options.page->allFinite() && options.page->minCoeff() > 0), "Invalid page size.");
    const std::string root = graph.trunk.empty() ? graph.nodes.begin()->first : graph.trunk.front();
    const auto steps = plan(graph, options, root);
    Search search{graph, options, steps, std::vector<Placed>(steps.size()), std::vector<double>(steps.size())};
    auto& first = search.placed.front();
    first.point.setZero();
    const Point half = graph.nodes.at(root).size / 2;
    first.bounds = first.node = {-half, half};
    double longest = 0;
    for (const auto& [id, edge] : graph.segments) longest = std::max(longest, edge.length);
    // Compress long runs more than short ones. Each trial uses one strictly
    // increasing function for the whole tree. The lettering keeps its size.
    for (int trial = 0; trial < (options.page ? 24 : 1); ++trial) {
        const double factor = options.page && longest > 0 ? std::pow(1.5, trial) / longest : 0;
        for (size_t i = 1; i < steps.size(); ++i) {
            const auto& step = steps[i];
            const double length = step.edge->length;
            const double drawn = factor > 0 ? std::log1p(factor * length) / factor : length;
            const auto held = options.page && step.held ? step.held->drawn : std::nullopt;
            require(!held || (std::isfinite(*held) && *held > 0), "Choose a positive diagram length.");
            search.lengths[i] = held.value_or(drawn) / (step.cut ? 2 : 1);
        }
        search.attempts = 0;
        if (search.place(1, first.bounds) < 0) return search.result(root);
    }
    throw std::runtime_error("No clear layout found. Allow more space or release a saved branch.");
}

} // namespace bl::route::flat
