#include "doc/RouteBranches.h"

#include "doc/Document.h"
#include "doc/RoutePlan.h"
#include "route/Path.h"

#include <QSet>
#include <algorithm>
#include <cmath>
#include <queue>
#include <stdexcept>

namespace bl::doc {
namespace {
using Kind = RouteNode::Kind;
using Ids = std::vector<QUuid>;

[[noreturn]] void refuse(const QString& why) {
    throw std::invalid_argument(why.toStdString());
}

template <class Items> auto& find(Items& items, QUuid id) {
    const auto it = std::ranges::find_if(items, [&](const auto& item) { return item.id == id; });
    if (it == items.end())
        refuse(QObject::tr("Choose an existing guide, segment or wire."));
    return *it;
}

bool has(const Ids& ids, QUuid id) {
    return std::ranges::find(ids, id) != ids.end();
}
bool touches(const RouteSegment& s, QUuid id) {
    return s.nodes.front() == id || s.nodes.back() == id;
}
QUuid other(const RouteSegment& s, QUuid id) {
    if (!touches(s, id))
        refuse(QObject::tr("Choose a segment ending at this junction."));
    return s.nodes.front() == id ? s.nodes.back() : s.nodes.front();
}

void prune(RouteGraph& graph) {
    std::erase_if(graph.segments, [](const auto& s) { return s.wires.empty(); });
    std::erase_if(graph.nodes, [&](const auto& n) {
        return std::ranges::none_of(graph.segments, [&](const auto& s) { return has(s.nodes, n.id); });
    });
}

BuiltRoute::Way way(const RouteGraph& graph, QUuid wire) {
    QMap<QUuid, Ids> incident;
    size_t count = 0;
    for (const auto& s : graph.segments) {
        if (!has(s.wires, wire))
            continue;
        incident[s.nodes.front()].push_back(s.id);
        incident[s.nodes.back()].push_back(s.id);
        ++count;
    }
    const auto problem = QObject::tr("Give each wire one continuous path between two different ends.");
    BuiltRoute::Way result;
    for (const auto& n : graph.nodes) {
        const auto degree = incident.value(n.id).size();
        if (degree > 2 || (degree == 2 && n.kind == Kind::Splice))
            refuse(problem);
        if (degree == 1 && result.ends.empty())
            result.ends.push_back(n.id);
    }
    if (result.ends.empty())
        refuse(problem);
    for (;;) {
        const auto at = result.ends.back();
        const auto& next = incident[at];
        const auto previous = result.segments.empty() ? QUuid() : result.segments.back();
        const auto it = std::ranges::find_if(next, [&](QUuid id) { return id != previous; });
        if (it == next.end())
            break;
        result.segments.push_back(*it);
        result.ends.push_back(other(find(graph.segments, *it), at));
        if (result.segments.size() > count)
            refuse(problem);
    }
    if (result.segments.size() != count)
        refuse(problem);
    return result;
}

gp_Pnt place(const BuiltRoute& built, QUuid id, double fraction) {
    const auto path = built.paths.value(id);
    if (!path || !(fraction > 0 && fraction < 1))
        refuse(QObject::tr("Choose a position inside the segment."));
    const auto p = path->at(fraction * path->length).point;
    return {p.x(), p.y(), p.z()};
}

// The pins may be joined by more than one run. Prefer the shortest
// existing path by guide lengths unless the caller chose particular segments.
Ids shortest(const RouteGraph& graph, QUuid start, QUuid finish) {
    using Step = std::pair<double, QUuid>;
    std::priority_queue<Step, std::vector<Step>, std::greater<>> pending;
    QMap<QUuid, double> distance;
    QMap<QUuid, QUuid> previous;
    distance[start] = 0;
    pending.emplace(0, start);
    while (!pending.empty()) {
        const auto [cost, at] = pending.top();
        pending.pop();
        if (at == finish)
            break;
        if (cost > distance[at])
            continue;
        if (at != start && find(graph.nodes, at).kind == Kind::Splice)
            continue;
        for (const auto& s : graph.segments) {
            if (!touches(s, at))
                continue;
            const auto to = other(s, at);
            double candidate = cost;
            for (size_t i = 1; i < s.nodes.size(); ++i)
                candidate += find(graph.nodes, s.nodes[i - 1]).at.Distance(find(graph.nodes, s.nodes[i]).at);
            if (distance.contains(to) && distance[to] <= candidate)
                continue;
            distance[to] = candidate;
            previous[to] = s.id;
            pending.emplace(candidate, to);
        }
    }
    Ids path;
    for (auto at = finish; previous.contains(at);) {
        path.push_back(previous[at]);
        at = other(find(graph.segments, path.back()), at);
    }
    std::ranges::reverse(path);
    return path;
}
} // namespace

RouteAxes traceBranches(const RouteGraph& graph, BuiltRoute& built) {
    RouteAxes result;
    QMap<QUuid, Ids> incident;
    for (const auto& s : graph.segments) {
        if (s.nodes.size() < 2 || s.nodes.front() == s.nodes.back() || s.wires.empty())
            refuse(QObject::tr("Give each segment two ends and at least one wire."));
        QSet<QUuid> seen;
        for (auto id : s.nodes) {
            if (seen.contains(id) || !built.nodes.contains(id))
                refuse(QObject::tr("Check the route guides."));
            seen.insert(id);
        }
        if (QSet<QUuid>(s.wires.begin(), s.wires.end()).size() != qsizetype(s.wires.size()))
            refuse(QObject::tr("A wire cannot use a segment twice."));
        incident[s.nodes.front()].push_back(s.id);
        incident[s.nodes.back()].push_back(s.id);
    }
    for (const auto& w : graph.wires)
        built.ways.insert(w.id, way(graph, w.id));
    for (const auto& node : graph.nodes) {
        const auto ids = incident.value(node.id);
        if (node.kind == Kind::Splice && (!(node.spliceLength > 0) || !std::isfinite(node.spliceLength) ||
                                          node.spliceKind.trimmed().isEmpty() || ids.size() < 2))
            refuse(QObject::tr("Set the splice kind and a positive length between two runs."));
        QSet<QUuid> paired;
        for (auto [a, b] : node.pairs) {
            for (auto id : {a, b}) {
                const auto ends = built.ways.value(id).ends;
                if (paired.contains(id) || ends.empty() ||
                    (ends.front() != node.id && ends.back() != node.id))
                    refuse(QObject::tr("Remove the splice before diverting a wire that ends there."));
                paired.insert(id);
            }
        }
        if (ids.size() < 2)
            continue;
        // Pick the busiest incoming segment, then propagate the side of
        // the junction through every wire which passes from one to another.
        const auto run = [&](QUuid id) -> const RouteSegment& { return find(graph.segments, id); };
        const auto away = [&](QUuid id) {
            const auto& nodes = run(id).nodes;
            const auto near = nodes.front() == node.id ? nodes[1] : nodes[nodes.size() - 2];
            const gp_Vec v(built.nodes.value(node.id).at, built.nodes.value(near).at);
            if (v.Magnitude() < 1e-6)
                refuse(QObject::tr("Move the guide away from the junction."));
            return gp_Dir(v);
        };
        const auto root = *std::ranges::max_element(ids, {}, [&](QUuid id) { return run(id).wires.size(); });
        const auto axis = built.nodes.value(node.id).direction.value_or(away(root));
        QMap<QUuid, int> sign;
        Ids pending;
        const auto propagate = [&](QUuid seed) {
            sign[seed] = away(seed).Dot(axis) < 0 ? -1 : 1;
            pending.push_back(seed);
            while (!pending.empty()) {
                const auto current = pending.back();
                pending.pop_back();
                for (auto id : ids) {
                    if (id == current)
                        continue;
                    if (std::ranges::none_of(run(id).wires,
                                             [&](QUuid w) { return has(run(current).wires, w); }))
                        continue;
                    if (sign.contains(id)) {
                        if (sign[id] == sign[current])
                            refuse(QObject::tr("Split the junction so no wire doubles back."));
                        continue;
                    }
                    sign[id] = -sign[current];
                    pending.push_back(id);
                }
            }
        };
        propagate(root);
        for (auto id : ids) {
            if (!sign.contains(id))
                propagate(id);
            result[{node.id, id}] = sign[id] > 0 ? axis : axis.Reversed();
        }
    }
    return result;
}

void measureBranches(const RouteGraph& graph, BuiltRoute& built) {
    for (const auto& wire : graph.wires) {
        auto& way = built.ways[wire.id];
        for (const auto& id : way.segments) {
            const auto& path = *built.paths.value(id);
            way.length += path.length;
            // For a fixed offset r, the parallel curve differs by at most
            // r times the integrated absolute curvature (turning in radians).
            const double room = std::max(0., (built.diameters.value(id) - wire.diameter) / 2);
            way.offsetError += room * path.turning;
        }
        if (way.length <= 0)
            refuse(QObject::tr("Shorten the splice or move it away from the end."));
    }
}

void addRouteWire(RouteGraph& graph, RouteWire wire, QUuid from, QUuid to, const Ids& via) {
    if (from == to)
        refuse(QObject::tr("Choose different wire ends."));
    find(graph.nodes, from);
    find(graph.nodes, to);
    const auto endpoint = [&](QUuid id) {
        return std::ranges::any_of(graph.segments, [&](const auto& s) { return touches(s, id); });
    };
    const auto knownEnd = endpoint(to);
    if (!endpoint(from) ||
        (!knownEnd && std::ranges::any_of(graph.segments, [&](const auto& s) { return has(s.nodes, to); })))
        refuse(QObject::tr("Choose a segment end or add a junction at the guide first."));
    auto path = via.empty() ? shortest(graph, from, to) : via;
    if (knownEnd && path.empty())
        refuse(QObject::tr("Choose connected ends. A wire must stop at a splice."));
    if (path.empty()) {
        auto& segment = graph.segments.emplace_back();
        segment.nodes = {from, to};
        segment.smooth = false;
        graph.individual = false;
        path.push_back(segment.id);
    }
    auto at = from;
    for (auto id : path) {
        auto& s = find(graph.segments, id);
        at = other(s, at);
        s.wires.push_back(wire.id);
    }
    if (at != to)
        refuse(QObject::tr("End the path at the selected pin."));
    graph.wires.push_back(wire);
    way(graph, wire.id);
}

QUuid divideRoute(RouteGraph& graph, const BuiltRoute& built, QUuid id, double fraction,
                  const QString& splice, double length) {
    auto& s = find(graph.segments, id);
    const auto path = built.paths.value(id);
    RouteNode n;
    n.at = place(built, id, fraction);
    n.kind = splice.isEmpty() ? Kind::Junction : Kind::Splice;
    n.spliceKind = splice;
    n.spliceLength = n.kind == Kind::Splice ? length : 0;
    auto where = s.nodes.begin() + 1;
    const double along = fraction * path->length;
    while (where != s.nodes.end() - 1) {
        const auto p = built.nodes.value(*where).at;
        const double distance = path->nearest({p.X(), p.Y(), p.Z()}).distance;
        if (std::abs(distance - along) <= n.spliceLength / 2 + 1e-6)
            refuse(QObject::tr("Choose a position clear of the guide."));
        if (distance >= along)
            break;
        ++where;
    }
    RouteSegment tail = s;
    tail.id = QUuid::createUuid();
    tail.nodes.assign(where, s.nodes.end());
    tail.nodes.insert(tail.nodes.begin(), n.id);
    s.nodes.erase(where, s.nodes.end());
    s.nodes.push_back(n.id);
    graph.nodes.push_back(n);
    graph.segments.push_back(tail);
    if (n.kind == Kind::Splice) {
        if (!(length > 0 && length / 2 < std::min(along, path->length - along)))
            refuse(QObject::tr("Fit the full splice length inside the run."));
        graph.nodes.back().kind = Kind::Junction;
        for (auto old : tail.wires) {
            auto next = find(graph.wires, old);
            next.id = QUuid::createUuid();
            const auto ordered = way(graph, old);
            const auto index = std::ranges::find(ordered.ends, n.id) - ordered.ends.begin();
            const bool forward = ordered.segments.at(index) == tail.id;
            for (size_t i = 0; i < ordered.segments.size(); ++i) {
                if ((i >= size_t(index)) != forward)
                    continue;
                auto& wires = find(graph.segments, ordered.segments[i]).wires;
                std::ranges::replace(wires, old, next.id);
            }
            const auto far = forward ? ordered.ends.back() : ordered.ends.front();
            for (auto& [a, b] : find(graph.nodes, far).pairs) {
                if (a == old)
                    a = next.id;
                if (b == old)
                    b = next.id;
            }
            graph.wires.push_back(next);
            graph.nodes.back().pairs.emplace_back(old, next.id);
        }
        graph.nodes.back().kind = Kind::Splice;
    }
    graph.individual = false;
    return n.id;
}

void slideJunction(RouteGraph& graph, const BuiltRoute& built, QUuid junction, QUuid segment,
                   double fraction) {
    auto& n = find(graph.nodes, junction);
    const auto& s = find(graph.segments, segment);
    if ((n.kind != Kind::Junction && n.kind != Kind::Splice) || !touches(s, junction))
        refuse(QObject::tr("Choose a junction and an adjoining segment."));
    if (s.nodes.size() > 2) {
        const auto guide = s.nodes.front() == junction ? s.nodes[1] : s.nodes[s.nodes.size() - 2];
        const auto p = built.nodes.value(guide).at;
        const auto path = built.paths.value(segment);
        if (!path)
            refuse(QObject::tr("Choose a built segment."));
        const auto d = path->nearest({p.X(), p.Y(), p.Z()}).distance;
        if (fraction * path->length + n.spliceLength / 2 >=
            (s.nodes.front() == junction ? d : path->length - d))
            refuse(QObject::tr("Keep the junction before the next guide."));
    }
    n.at = place(built, segment, s.nodes.front() == junction ? fraction : 1 - fraction);
}

void removeSplice(RouteGraph& graph, QUuid splice) {
    auto& node = find(graph.nodes, splice);
    if (node.kind != Kind::Splice)
        refuse(QObject::tr("Choose a splice."));
    for (const auto& [before, after] : node.pairs) {
        for (auto& s : graph.segments)
            std::ranges::replace(s.wires, after, before);
        for (auto& n : graph.nodes) {
            if (n.id == splice)
                continue;
            for (auto& [a, b] : n.pairs) {
                if (a == after)
                    a = before;
                if (b == after)
                    b = before;
            }
        }
        std::erase_if(graph.wires, [&](const auto& w) { return w.id == after; });
    }
    node.kind = Kind::Junction;
    node.spliceKind.clear();
    node.spliceLength = 0;
    node.pairs.clear();
    // Remove a redundant cut only if nothing else now ends here.
    std::vector<RouteSegment*> touching;
    for (auto& s : graph.segments)
        if (touches(s, splice))
            touching.push_back(&s);
    if (touching.size() != 2 || touching.front()->wires != touching.back()->wires)
        return;
    auto& a = *touching.front();
    auto& b = *touching.back();
    if (a.nodes.front() == splice)
        std::ranges::reverse(a.nodes);
    if (b.nodes.back() == splice)
        std::ranges::reverse(b.nodes);
    a.nodes.pop_back();
    a.nodes.insert(a.nodes.end(), b.nodes.begin() + 1, b.nodes.end());
    b.wires.clear();
    prune(graph);
}

void pullBranch(RouteGraph& graph, const BuiltRoute& built, QUuid segment, double fraction, RouteNode end,
                QUuid wire) {
    const auto junction = divideRoute(graph, built, segment, fraction);
    auto& tail = graph.segments.back();
    if (!has(tail.wires, wire) || tail.wires.size() < 2)
        refuse(QObject::tr("Choose one wire from a bundle."));
    const auto ordered = way(graph, wire);
    const auto index = std::ranges::find(ordered.ends, junction) - ordered.ends.begin();
    const bool forward = ordered.segments.at(index) == tail.id;
    for (size_t i = 0; i < ordered.segments.size(); ++i) {
        if ((i >= size_t(index)) != forward)
            continue;
        std::erase(find(graph.segments, ordered.segments[i]).wires, wire);
    }
    graph.nodes.push_back(end);
    const double radius = tail.radius;
    auto& branch = graph.segments.emplace_back();
    branch.smooth = false;
    branch.radius = radius;
    branch.nodes = {junction, end.id};
    branch.wires.push_back(wire);
    prune(graph);
}

void separateRun(RouteGraph& graph, QUuid segment, QUuid wire, RouteNode guide) {
    auto& trunk = find(graph.segments, segment);
    if (!has(trunk.wires, wire) || trunk.wires.size() < 2)
        refuse(QObject::tr("Choose a wire from a shared run."));
    RouteSegment separate;
    separate.nodes = {trunk.nodes.front(), guide.id, trunk.nodes.back()};
    separate.wires.push_back(wire);
    separate.smooth = false;
    separate.radius = trunk.radius;
    std::erase(trunk.wires, wire);
    graph.nodes.push_back(guide);
    graph.segments.push_back(separate);
    graph.individual = false;
}

void joinRuns(RouteGraph& graph, QUuid keep, QUuid remove) {
    auto& a = find(graph.segments, keep);
    auto& b = find(graph.segments, remove);
    if (keep == remove || !touches(a, b.nodes.front()) || !touches(a, b.nodes.back()))
        refuse(QObject::tr("Choose two different runs between the same two junctions."));
    for (auto wire : b.wires) {
        if (has(a.wires, wire))
            refuse(QObject::tr("A wire cannot double back on its own segment."));
        a.wires.push_back(wire);
    }
    b.wires.clear();
    prune(graph);
}

void dropRouteWires(RouteGraph& graph, const std::vector<QUuid>& wires) {
    for (auto& s : graph.segments)
        std::erase_if(s.wires, [&](auto id) { return has(wires, id); });
    prune(graph);
}

void editRoute(Document& document, QUuid feature, RouteGraph graph,
               const std::function<void(PartModel&)>& addLinks) {
    const auto next = std::make_shared<RouteGraph>(std::move(graph));
    const bool changed = document.transact(
        QObject::tr("Edit Route"),
        [&](PartModel& m) {
            auto* f = m.feature(feature);
            if (!f || !f->route)
                refuse(QObject::tr("Select a Route feature."));
            if (next->prepared && next->prepared == f->route->prepared) {
                // A branch moved by hand no longer follows the saved directions.
                auto plan = std::make_shared<PreparedPaths>(*next->prepared);
                for (const auto& w : next->wires) {
                    const auto runs = [&](const RouteGraph& graph) {
                        std::vector<QUuid> result;
                        for (const auto& s : graph.segments) if (has(s.wires, w.id)) {
                            for (auto id : s.nodes) {
                                result.push_back(id);
                                const auto& at = find(graph.nodes, id).at;
                                if (!f->routed) continue; // it could not be built, so nothing moved from where it was
                                if (auto old = f->routed->nodes.constFind(id); old == f->routed->nodes.cend() ||
                                    !at.IsEqual(old->at, 1e-6)) result.push_back({});
                            }
                        }
                        return result;
                    };
                    if (runs(*next) != runs(*f->route)) plan->courses.remove(w.id);
                }
                next->prepared = plan;
            }
            f->route = next;
            f->body = next->segments.front().id;
            if (addLinks)
                addLinks(m);
            std::erase_if(m.external, [&](const auto& link) {
                return link.feature == feature && link.kind == ExternalReference::Kind::Route &&
                       std::ranges::none_of(next->nodes, [&](const auto& n) { return n.link == link.id; });
            });
            return true;
        },
        [&](const PartModel& m) {
            const auto* f = m.feature(feature);
            if (!f || !f->routed)
                refuse(f && !f->message.isEmpty() ? f->message : QObject::tr("The route cannot be built."));
            return true;
        });
    if (!changed)
        refuse(document.editError().isEmpty() ? QObject::tr("The route could not be changed.")
                                              : document.editError());
}
} // namespace bl::doc
