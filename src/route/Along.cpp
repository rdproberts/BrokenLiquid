#include "route/Along.h"

#include "route/Bundle.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <stdexcept>

namespace bl::route {
namespace {
constexpr double eps = 1e-6; // mm, for joining ends
constexpr double infinity = std::numeric_limits<double>::infinity();
double distance(const Guide& a, const Guide& b) {
    return (a.point - b.point).norm();
}
double fraction(const Stretch& e, const Vector& p) {
    const Vector v = e.to.point - e.from.point;
    return std::clamp((p - e.from.point).dot(v) / v.squaredNorm(), 0., 1.);
}

struct Link {
    int a, b;
    Passage step;
    double length;
};
struct Vertex {
    Guide guide;
    std::vector<int> exits;
};
struct Network {
    std::vector<Vertex> nodes;
    std::vector<Link> links;
    std::map<double, std::vector<int>> byX;
    int node(Guide p) {
        for (auto i = byX.lower_bound(p.point.x() - eps); i != byX.end() && i->first <= p.point.x() + eps;
             ++i)
            for (auto j : i->second)
                if (distance(nodes[j].guide, p) <= eps) {
                    if (p.direction)
                        nodes[j].guide = p;
                    return j;
                }
        auto index = int(nodes.size());
        byX[p.point.x()].push_back(index);
        nodes.push_back({p, {}});
        return index;
    }
    void connect(int a, int b, Passage step) {
        if (a == b)
            return;
        nodes[a].exits.push_back(int(links.size()));
        links.push_back({a, b, step, distance(nodes[a].guide, nodes[b].guide)});
    }
};
using Cuts = std::vector<std::vector<double>>;
Cuts crossings(std::span<const Stretch> paths) {
    Cuts cuts(paths.size(), {0., 1.});
    // Join T ends and true 3D intersections. Lines crossing in a view alone stay apart.
    for (size_t i = 0; i < paths.size(); ++i) {
        const auto& a = paths[i];
        const Vector u = a.to.point - a.from.point;
        for (size_t j = 0; j < i; ++j) {
            const auto& b = paths[j];
            const Vector v = b.to.point - b.from.point, w = b.from.point - a.from.point, cross = u.cross(v);
            const auto touch = [&](double s, double t) {
                if (s >= 0 && s <= 1 && t >= 0 && t <= 1 && (u * s - w - v * t).norm() <= eps) {
                    cuts[i].push_back(s);
                    cuts[j].push_back(t);
                }
            };
            if (cross.squaredNorm() > 1e-18 * u.squaredNorm() * v.squaredNorm()) {
                touch(w.cross(v).dot(cross) / cross.squaredNorm(),
                      w.cross(u).dot(cross) / cross.squaredNorm());
            }
            for (double s : {0., 1.}) {
                touch(s, fraction(b, on(a, s).point));
                touch(fraction(a, on(b, s).point), s);
            }
        }
    }
    for (auto& list : cuts) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return cuts;
}
Network split(std::span<const Stretch> paths, const Cuts& cuts, const Lead& wire,
              const std::vector<double>& prices, double penalty, double reach) {
    Network net;
    const auto attached = [&](const Guide& g) {
        return std::ranges::any_of(paths, [&](const Stretch& e) {
            return distance(on(e, fraction(e, g.point)), g) <= eps;
        });
    };
    const bool start = attached(wire.from), finish = attached(wire.to);
    for (size_t i = 0; i < paths.size(); ++i) {
        auto list = cuts[i];
        // Minimise penalty * hypot(h, x) - price * x along the guide, where
        // h is the perpendicular distance and x the advance from its foot.
        const auto approach = [&](const Guide& end, bool fixed) {
            auto& e = paths[i];
            const Vector u = e.to.point - e.from.point;
            double t = (end.point - e.from.point).dot(u) / u.squaredNorm();
            double h = (end.point - e.from.point - t * u).norm();
            if (fixed && h > eps)
                return;
            if (t >= 0 && t <= 1)
                list.push_back(t);
            if (fixed || h > reach || prices[i] >= penalty)
                return;
            double rate = prices[i] / penalty;
            double step = std::min(h * rate / std::sqrt(1 - rate * rate),
                                   std::sqrt(reach * reach - h * h)) / u.norm();
            for (auto at : {t - step, t + step})
                if (at > 0 && at < 1)
                    list.push_back(at);
        };
        approach(wire.from, start);
        approach(wire.to, finish);
        std::sort(list.begin(), list.end());
        int from = net.node(paths[i].from);
        double at = 0;
        for (double t : list) {
            int to = net.node(on(paths[i], t));
            if (from == to)
                continue;
            net.connect(from, to, {i, at, t});
            net.connect(to, from, {i, t, at});
            from = to;
            at = t;
        }
    }
    return net;
}

bool fits(const Lead& wire, const Network& net, const std::vector<int>& path, double& length) {
    std::vector<Guide> guides{wire.from};
    auto append = [&](int index) {
        auto g = net.nodes[index].guide;
        if (distance(guides.back(), g) <= eps)
            return;
        if (guides.size() >= 2 && !guides.back().direction) {
            auto& b = guides.back();
            auto& a = guides[guides.size() - 2];
            if ((b.point - a.point).normalized().dot((g.point - b.point).normalized()) > 1 - 1e-12) {
                b = g;
                return;
            }
        }
        guides.push_back(g);
    };
    if (!path.empty())
        append(net.links[path.front()].a);
    for (int id : path)
        append(net.links[id].b);
    if (distance(guides.back(), wire.to) <= eps)
        guides.back() = wire.to;
    else
        guides.push_back(wire.to);
    for (size_t i = 1; i + 1 < guides.size(); ++i) {
        if (!guides[i].direction)
            continue;
        if (guides[i].direction->dot(guides[i + 1].point - guides[i - 1].point) < 0)
            guides[i].direction = -*guides[i].direction;
    }
    try {
        double r = std::max(wire.radius, wire.diameter / 2 + 1e-4);
        auto result = fit(guides, Style::Straight, r);
        length = result.length;
        return result.tightest.radius + 1e-8 >= r;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

// A circular turn at b needs this much straight line on either side.
double setback(const Vector& a, const Vector& b, const Vector& c, double radius) {
    if ((a - b).norm() <= eps || (c - b).norm() <= eps)
        return 0;
    auto dot = (b - a).normalized().dot((c - b).normalized());
    if (dot <= -1 + 1e-12)
        return infinity;
    return radius * std::sqrt(std::max(0., (1 - dot) / (1 + dot)));
}

Course search(const Network& net, const Lead& w, const std::vector<double>& prices, double penalty,
              double reach) {
    Course out;
    double entry = reach, exit = reach;
    for (auto& v : net.nodes) {
        if (distance(v.guide, w.from) <= eps)
            entry = eps;
        if (distance(v.guide, w.to) <= eps)
            exit = eps;
    }
    // Dijkstra's shortest path algorithm (1959). Each label arrives along a
    // directed link. A dearer arrival can still win if it leaves more bend room.
    struct Label {
        int link, parent;
        double cost, used;
    };
    std::vector<Label> labels;
    std::vector<std::vector<int>> at(net.links.size());
    using Order = std::pair<double, int>;
    std::priority_queue<Order, std::vector<Order>, std::greater<>> queue;
    auto push = [&](int id, int parent, double cost, double used) {
        auto& l = net.links[id];
        if (!std::isfinite(prices[l.step.edge]) || used > l.length + eps)
            return;
        cost += l.length * prices[l.step.edge];
        for (int index : at[id])
            if (labels[index].cost <= cost && labels[index].used <= used + eps)
                return;
        int index = int(labels.size());
        at[id].push_back(index);
        labels.push_back({id, parent, cost, used});
        queue.emplace(cost, index);
    };
    double radius = std::max(w.radius, w.diameter / 2 + 1e-4);
    for (int i = 0; i < int(net.links.size()); ++i) {
        auto& link = net.links[i];
        auto& start = net.nodes[link.a].guide;
        double length = distance(start, w.from);
        if (length > entry)
            continue;
        double used = setback(w.from.point, start.point, net.nodes[link.b].guide.point, radius);
        if (used <= length + eps)
            push(i, -1, penalty * length, used);
    }
    double best = infinity;
    while (!queue.empty()) {
        auto [cost, index] = queue.top();
        queue.pop();
        if (cost >= best)
            break;
        const auto current = labels[index];
        auto& link = net.links[current.link];
        auto& a = net.nodes[link.a].guide;
        auto& b = net.nodes[link.b].guide;
        double length = distance(b, w.to), candidate = cost + length * penalty;
        if (length <= exit && candidate < best) {
            std::vector<int> path;
            for (int i = index; i >= 0; i = labels[i].parent)
                path.push_back(labels[i].link);
            std::reverse(path.begin(), path.end());
            double actual = 0;
            if (fits(w, net, path, actual)) {
                out = {};
                best = out.cost = candidate;
                out.length = actual;
                for (int id : path) {
                    auto step = net.links[id].step;
                    if (!out.way.empty() && out.way.back().edge == step.edge)
                        out.way.back().to = step.to;
                    else
                        out.way.push_back(step);
                }
            }
        }
        for (auto next : net.nodes[link.b].exits) {
            auto& other = net.links[next];
            bool passed = false; // nowhere twice, not even to turn round on a loop
            for (int i = index; i >= 0 && !passed; i = labels[i].parent)
                passed = net.links[labels[i].link].a == other.b;
            if (passed)
                continue;
            auto& c = net.nodes[other.b].guide;
            double used = setback(a.point, b.point, c.point, radius);
            if (used + current.used > link.length + eps)
                continue;
            push(next, index, cost, used);
        }
    }
    if (out.way.empty()) {
        out.problem = "No path fits. Check the connections, available diameter and bend radius.";
        return out;
    }
    const double beside = distance(w.from, w.to);
    if ((entry > eps || exit > eps) && beside <= reach && penalty * beside < out.cost) {
        if (double actual = 0; fits(w, net, {}, actual))
            out = {{}, penalty * beside, actual, {}};
    }
    return out;
}
} // namespace

Guide on(const Stretch& e, double t) {
    if (t == 0)
        return e.from;
    if (t == 1)
        return e.to;
    return {e.from.point + t * (e.to.point - e.from.point), {}, 0};
}
Allocation along(std::span<const Stretch> paths, std::span<const Lead> wires, double penalty, double reach) {
    if (paths.empty() || !(penalty >= 1 && std::isfinite(penalty) && reach >= 0))
        throw std::invalid_argument(
            "Give connected paths, a non-negative reach and a departure cost of at least one.");
    for (auto& e : paths)
        if (!e.from.point.allFinite() || !e.to.point.allFinite() || distance(e.from, e.to) <= eps ||
            !(e.limit > 0 && std::isfinite(e.limit)))
            throw std::invalid_argument(
                "Give each stretch two distinct points and a positive diameter limit.");
    auto cuts = crossings(paths);
    Allocation result;
    result.courses.resize(wires.size());
    result.occupied.resize(paths.size());
    std::vector<std::vector<double>> loads(paths.size());
    std::map<std::vector<double>, double> cache;
    std::vector<size_t> order(wires.size());
    std::iota(order.begin(), order.end(), 0);
    auto fixed = [&](const Lead& w) {
        return w.use == Use::Locked || std::ranges::any_of(w.previous, [&](auto& p) {
                   return p.edge < paths.size() && paths[p.edge].use == Use::Locked;
               });
    };
    auto priority = [&](const Lead& w) { return fixed(w) ? 0 : w.use == Use::Preferred ? 1 : 2; };
    std::stable_sort(order.begin(), order.end(),
                     [&](auto a, auto b) { return priority(wires[a]) < priority(wires[b]); });
    for (auto index : order) {
        const auto& w = wires[index];
        if (!w.from.point.allFinite() || !w.to.point.allFinite() ||
            !(w.diameter > 0 && w.radius >= 0 && std::isfinite(w.radius + w.diameter)))
            throw std::invalid_argument("Check the wire diameter, radius and pin positions.");
        auto& answer = result.courses[index];
        if (w.use == Use::Forbidden && !fixed(w))
            continue;
        auto size = [&](size_t i) {
            auto& list = loads[i];
            list.push_back(w.diameter);
            auto [pos, added] = cache.try_emplace(list, 0.);
            if (added)
                pos->second = bundleDiameter(list);
            list.pop_back();
            return pos->second;
        };
        std::vector<double> prices(paths.size(), infinity);
        for (size_t i = 0; i < paths.size(); ++i) {
            auto& path = paths[i];
            if (path.use == Use::Forbidden || (!fixed(w) && path.use == Use::Locked) ||
                size(i) > path.limit + eps)
                continue;
            prices[i] = path.use == Use::Preferred ? .5 : 1.;
        }
        if (fixed(w)) {
            answer.way = w.previous;
            for (auto& s : w.previous) {
                if (s.edge >= paths.size() || !std::isfinite(prices[s.edge])) {
                    answer.problem = "A locked run no longer fits. Restore its path or unlock the wire.";
                    break;
                }
                double d = std::abs(s.to - s.from) * distance(paths[s.edge].from, paths[s.edge].to);
                answer.length += d;
                answer.cost += d * prices[s.edge];
            }
        } else
            answer = search(split(paths, cuts, w, prices, penalty, reach), w, prices, penalty, reach);
        if (!answer.problem.empty())
            continue;
        std::set<size_t> taken;
        for (auto& step : answer.way)
            if (taken.insert(step.edge).second) {
                result.occupied[step.edge] = size(step.edge);
                loads[step.edge].push_back(w.diameter);
            }
    }
    return result;
}
} // namespace bl::route
