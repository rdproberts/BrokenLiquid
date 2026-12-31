#include "doc/RoutePlan.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "doc/RouteBranches.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <ranges>

namespace bl::doc {
namespace {
using route::Use;
using Ids = std::vector<QUuid>;
using nlohmann::json;
using Kind = RouteNode::Kind;
constexpr double tol = 1e-6;

[[noreturn]] void refuse(const QString& why) {
    throw std::invalid_argument(why.toStdString());
}
route::Guide guide(const RouteNode& n) {
    route::Guide g{{n.at.X(), n.at.Y(), n.at.Z()}, {}, n.straight};
    if (auto d = n.direction)
        g.direction = route::Vector(d->X(), d->Y(), d->Z());
    return g;
}
gp_Pnt point(const route::Guide& p) {
    return {p.point.x(), p.point.y(), p.point.z()};
}
route::Stretch resolve(const PartModel& m, const PreparedStretch& path) {
    route::Stretch edge;
    edge.limit = path.diameter;
    edge.use = path.use;
    auto end = [&](const PathEnd& e) {
        RouteNode n;
        n.at = e.at;
        if (!e.clip.isNull()) {
            n.kind = Kind::Clip;
            n.connection = e.clip;
            if (auto why = locateRouteNode(n, m.connections); !why.isEmpty())
                refuse(why);
            for (auto& c : m.connections)
                if (c.id == e.clip && c.largest > 0)
                    edge.limit = std::min(edge.limit, c.largest);
        }
        return guide(n);
    };
    if (path.sketch.isNull()) {
        edge.from = end(path.from);
        edge.to = end(path.to);
    } else {
        auto* s = m.sketch(path.sketch);
        auto* line = s ? s->sketch.curve(path.line) : nullptr;
        if (!line || line->type != sketch::CurveType::Line)
            refuse(QObject::tr("Choose the missing guide line for %1.").arg(path.name));
        auto at = [&](sketch::Id id) {
            auto* p = s->sketch.point(id);
            if (!p)
                refuse(QObject::tr("Check the endpoints of the guide line."));
            auto pos = s->plane.Location().Translated(gp_Vec(s->plane.XDirection()) * p->x +
                                                      gp_Vec(s->plane.YDirection()) * p->y);
            return end({pos, {}});
        };
        edge.from = at(line->p1);
        edge.to = at(line->p2);
    }
    return edge;
}

struct Run {
    QUuid wire, a, b;
    double radius = 0;
};

// Split at all arrivals and departures before gathering the wires of each run.
// An ordinary bend inside a shared run is a guide, not a branch.
void combine(RouteGraph& graph, const BuiltRoute& built, QUuid feature,
             const std::vector<route::Stretch>& paths, const PreparedPaths& plan,
             const std::vector<Run>& runs, const route::Allocation& result) {
    QSet<QUuid> changed;
    for (auto& run : runs)
        changed.insert(run.wire);
    for (auto& s : graph.segments)
        std::erase_if(s.wires, [&](auto id) { return changed.contains(id); });
    std::erase_if(graph.segments, [](auto& s) { return s.wires.empty(); });
    QSet<QUuid> needed;
    for (auto& run : runs) {
        needed.insert(run.a);
        needed.insert(run.b);
    }
    for (auto& s : graph.segments)
        for (auto id : s.nodes)
            needed.insert(id);
    std::erase_if(graph.nodes, [&](auto& n) { return !needed.contains(n.id); });
    std::vector<std::vector<double>> cuts(paths.size());
    for (auto& trip : result.courses)
        for (auto& step : trip.way) {
            cuts[step.edge].push_back(step.from);
            cuts[step.edge].push_back(step.to);
        }
    for (auto& c : cuts) {
        std::sort(c.begin(), c.end());
        c.erase(std::unique(c.begin(), c.end()), c.end());
    }
    std::vector<RouteNode> guides;
    auto vertex = [&](size_t index, double t) {
        auto g = route::on(paths[index], t);
        auto p = point(g);
        auto& stretch = plan.paths[index];
        auto clip = t == 0 ? stretch.from.clip : t == 1 ? stretch.to.clip : QUuid{};
        for (auto& n : guides)
            if (n.at.IsEqual(p, tol)) {
                if (!clip.isNull()) {
                    n.connection = clip;
                    n.kind = Kind::Clip;
                    n.direction = gp_Dir(g.direction->x(), g.direction->y(), g.direction->z());
                    n.straight = g.straight;
                }
                return n.id;
            }
        auto& n = guides.emplace_back();
        QByteArray name = "guide/" + stretch.name.toUtf8() + "/" + QByteArray::number(t, 'g', 17);
        do {
            n.id = QUuid::createUuidV5(feature, name);
            name += "+"; // a run changed by hand may still have the one that was here
        } while (std::ranges::find(graph.nodes, n.id, &RouteNode::id) != graph.nodes.end());
        n.at = p;
        if (!clip.isNull()) {
            n.connection = clip;
            n.kind = Kind::Clip;
            n.direction = gp_Dir(g.direction->x(), g.direction->y(), g.direction->z());
            n.straight = g.straight;
        }
        return n.id;
    };
    std::vector<RouteSegment> pieces;
    QMap<std::pair<QUuid, QUuid>, int> byEnds;
    for (size_t i = 0; i < runs.size(); ++i) {
        auto& run = runs[i];
        auto& trip = result.courses[i];
        Ids nodes{run.a};
        auto a = built.nodes.value(run.a).at, b = built.nodes.value(run.b).at;
        for (auto& step : trip.way) {
            auto enter = [&](double t) {
                if (t < std::min(step.from, step.to) || t > std::max(step.from, step.to))
                    return;
                auto p = point(route::on(paths[step.edge], t));
                if (p.IsEqual(a, tol) || p.IsEqual(b, tol))
                    return;
                auto id = vertex(step.edge, t);
                if (nodes.back() != id)
                    nodes.push_back(id);
            };
            if (step.from < step.to)
                for (double t : cuts[step.edge])
                    enter(t);
            else
                for (double t : cuts[step.edge] | std::views::reverse)
                    enter(t);
        }
        nodes.push_back(run.b);
        for (size_t j = 1; j < nodes.size(); ++j) {
            auto key = std::minmax(nodes[j - 1], nodes[j]);
            if (!byEnds.contains(key)) {
                byEnds[key] = int(pieces.size());
                auto& s = pieces.emplace_back();
                s.nodes = {nodes[j - 1], nodes[j]};
                s.smooth = false;
            }
            auto& piece = pieces[byEnds.value(key)];
            piece.wires.push_back(run.wire);
            piece.radius = std::max(piece.radius, run.radius);
        }
    }
    QMap<QUuid, std::vector<int>> incident;
    for (int i = 0; i < int(pieces.size()); ++i)
        for (auto id : pieces[i].nodes)
            incident[id].push_back(i);
    for (auto& n : guides) {
        if (n.kind == Kind::Free && incident[n.id].size() > 2)
            n.kind = Kind::Junction;
        graph.nodes.push_back(n);
    }
    QSet<int> used;
    for (int i = 0; i < int(pieces.size()); ++i) {
        if (used.contains(i))
            continue;
        used.insert(i);
        RouteSegment s = pieces[i];
        for (int side = 0; side < 2; ++side) {
            while (!needed.contains(s.nodes.back()) && incident[s.nodes.back()].size() == 2) {
                auto& pair = incident[s.nodes.back()];
                int next = used.contains(pair[0]) ? pair[1] : pair[0];
                if (used.contains(next) || pieces[next].wires != s.wires)
                    break;
                used.insert(next);
                auto& ends = pieces[next].nodes;
                s.nodes.push_back(ends.front() == s.nodes.back() ? ends.back() : ends.front());
            }
            std::reverse(s.nodes.begin(), s.nodes.end());
        }
        QByteArray name = "run";
        for (auto id : s.nodes)
            name += id.toRfc4122();
        do {
            s.id = QUuid::createUuidV5(feature, name);
            name += "+";
        } while (std::ranges::find(graph.segments, s.id, &RouteSegment::id) != graph.segments.end());
        graph.segments.push_back(std::move(s));
    }
}

std::string key(QUuid id) {
    return id.toString(QUuid::WithoutBraces).toStdString();
}
QUuid idOf(const json& s) {
    QUuid id(QString::fromStdString(s.get<std::string>()));
    if (id.isNull())
        refuse(QObject::tr("A path has lost its reference."));
    return id;
}
Use mode(int n) {
    if (n < 0 || n > 3)
        refuse(QObject::tr("Unknown path setting."));
    return static_cast<Use>(n);
}
} // namespace

QString wireNumber(const RouteGraph& graph, const RouteWire& wire) {
    if (graph.snapshot && graph.snapshot->rows.contains(wire.id))
        return graph.snapshot->rows.value(wire.id).number;
    return wire.name;
}

Routing planRoutes(const PartModel& model, QUuid feature, PreparedPaths plan, double slack,
                   const std::optional<QSet<QUuid>>& wires, bool replaceManual) {
    auto* f = model.feature(feature);
    if (!f || !f->routed || !f->route)
        refuse(QObject::tr("Choose a built harness route."));
    if (!(slack >= 0 && std::isfinite(slack)))
        refuse(QObject::tr("Give a non-negative slack percentage."));
    Routing out;
    auto& graph = out.graph;
    graph = *f->route;
    auto& built = *f->routed;
    auto old = graph.prepared;
    if (old)
        plan.courses = old->courses;
    // A removed clip takes its stretches out of the proposal. Keep the old
    // graph until the user accepts the diversion.
    auto missing = [&](QUuid id) {
        return !id.isNull() && std::ranges::none_of(model.connections, [&](auto& c) {
            return c.id == id && c.kind == ConnectionKind::Clip;
        });
    };
    std::erase_if(plan.paths, [&](const auto& s) {
        if (!missing(s.from.clip) && !missing(s.to.clip))
            return false;
        if (s.use == Use::Locked)
            refuse(QObject::tr("Restore the missing clip on locked stretch %1.").arg(s.name));
        out.notes << QObject::tr("Removed %1 because its clip is missing.").arg(s.name);
        out.fill[s.name] = 0;
        return true;
    });
    if (plan.paths.empty())
        refuse(QObject::tr("No path remains. Add stretches or restore missing clips."));
    QMap<QString, size_t> keys;
    std::vector<route::Stretch> paths;
    for (auto& e : plan.paths) {
        if (e.name.trimmed().isEmpty() || keys.contains(e.name))
            refuse(QObject::tr("Give each stretch a different name."));
        keys[e.name] = paths.size();
        paths.push_back(resolve(model, e));
    }
    std::vector<Run> runs;
    std::vector<route::Lead> leads;
    for (auto& w : graph.wires) {
        auto way = built.ways.value(w.id);
        const auto name = wireNumber(graph, w);
        const auto previous = plan.courses.value(w.id);
        const bool planned = plan.courses.contains(w.id);
        auto rule = plan.rules.value(w.id);
        bool keep = rule == Use::Locked || rule == Use::Forbidden || (wires && !wires->contains(w.id));
        for (auto& step : previous)
            if (keys.contains(step.name) && paths[keys.value(step.name)].use == Use::Locked)
                keep = true;
        bool direct = way.segments.size() == 1 && std::ranges::any_of(graph.segments, [&](const auto& s) {
                          return s.id == way.segments.front() && s.nodes.size() == 2;
                      });
        if (previous.empty() && (keep || (!planned && !replaceManual && (!graph.snapshot || !direct)))) {
            out.notes << QObject::tr("%1 kept its existing path.").arg(name);
            continue;
        }
        if (way.ends.size() < 2)
            refuse(QObject::tr("Check both ends of %1.").arg(name));
        auto a = way.ends.front(), b = way.ends.back();
        if (built.nodes.value(a).kind == Kind::Splice || built.nodes.value(b).kind == Kind::Splice)
            refuse(QObject::tr("Keep wires ending at a splice on their hand-drawn paths."));
        auto& lead = leads.emplace_back();
        lead.from = guide(built.nodes.value(a));
        lead.to = guide(built.nodes.value(b));
        lead.diameter = w.diameter;
        double radius = 0;
        for (auto& segment : graph.segments)
            if (std::ranges::find(segment.wires, w.id) != segment.wires.end())
                radius = std::max(radius, segment.radius);
        lead.radius = std::max(radius, built.cuts.value(w.id).required);
        lead.use = keep ? Use::Locked : rule;
        if (keep) {
            for (auto& step : previous) {
                if (!keys.contains(step.name))
                    refuse(QObject::tr("Restore the locked stretch %1 or unlock %2.").arg(step.name, name));
                auto edge = keys.value(step.name);
                const auto original = std::ranges::find(old->paths, step.name, &PreparedStretch::name);
                if (original == old->paths.end())
                    refuse(QObject::tr("Restore the locked stretch %1.").arg(step.name));
                auto before = resolve(model, *original);
                for (auto at : {step.from, step.to})
                    if (!point(route::on(before, at)).IsEqual(point(route::on(paths[edge], at)), tol))
                        refuse(QObject::tr("Unlock %1 before moving %2.").arg(name, step.name));
                lead.previous.push_back({edge, step.from, step.to});
            }
            out.notes << QObject::tr("%1 kept its existing path.").arg(name);
        } else
            w.cut.slack = slack;
        runs.push_back({w.id, a, b, radius});
    }
    auto result = route::along(paths, leads, plan.penalty,
                               plan.reach.value_or(std::numeric_limits<double>::infinity()));
    // A wire without a way stays where it is and is named first. The others need not wait for it.
    QStringList left;
    for (size_t i = 0; i < runs.size();) {
        const auto& trip = result.courses[i];
        auto wire = std::ranges::find(graph.wires, runs[i].wire, &RouteWire::id);
        const auto name = wireNumber(graph, *wire);
        if (trip.problem.empty()) {
            if (trip.way.empty())
                out.notes << QObject::tr("%1 goes straight from pin to pin. The paths are a longer way.").arg(name);
            ++i;
            continue;
        }
        const auto why = QObject::tr("Wire %1. %2").arg(name, QString::fromStdString(trip.problem));
        if (leads[i].use == Use::Locked || !leads[i].previous.empty() || runs.size() == 1)
            refuse(why);
        left << QObject::tr("%1 It keeps its existing path.").arg(why);
        wire->cut = std::ranges::find(f->route->wires, wire->id, &RouteWire::id)->cut;
        plan.courses.remove(wire->id);
        runs.erase(runs.begin() + ptrdiff_t(i));
        leads.erase(leads.begin() + ptrdiff_t(i));
        result.courses.erase(result.courses.begin() + ptrdiff_t(i));
    }
    out.notes = left + out.notes;
    for (size_t i = 0; i < runs.size(); ++i) {
        auto id = runs[i].wire;
        const auto& trip = result.courses[i];
        auto& steps = plan.courses[id];
        steps.clear();
        for (auto& s : trip.way)
            steps.append({plan.paths[s.edge].name, s.from, s.to});
    }
    for (size_t i = 0; i < paths.size(); ++i)
        out.fill[plan.paths[i].name] = result.occupied[i];
    combine(graph, built, feature, paths, plan, runs, result);
    graph.prepared = std::make_shared<PreparedPaths>(std::move(plan));
    auto copy = model;
    auto* next = copy.feature(feature);
    next->route = std::make_shared<RouteGraph>(graph);
    next->body = graph.segments.front().id;
    rebuild(copy, &model);
    next = copy.feature(feature);
    if (!next || !next->routed)
        refuse(next && !next->message.isEmpty() ? next->message
                                                : QObject::tr("Check the proposed branches."));
    for (auto& run : runs)
        if (next->routed->cuts.value(run.wire).tight)
            refuse(QObject::tr("A wire would bend too tightly. Move the guides farther apart."));
    out.built = next->routed;
    out.lengths = next->routed->cuts;
    return out;
}

void forgetWires(RouteGraph& graph, const QSet<QUuid>& wires) {
    if (!graph.prepared || wires.empty())
        return;
    auto plan = std::make_shared<PreparedPaths>(*graph.prepared);
    for (auto id : wires) {
        plan->courses.remove(id);
        plan->rules.remove(id);
    }
    graph.prepared = plan;
}

void applyRoutes(Document& document, QUuid feature, Routing result) {
    editRoute(document, feature, std::move(result.graph));
}

json pathJson(const PreparedPaths& p) {
    json j{{"penalty", p.penalty}, {"paths", json::array()}};
    if (p.reach)
        j["reach"] = *p.reach;
    auto end = [](const PathEnd& e) -> json {
        if (!e.clip.isNull())
            return key(e.clip);
        return {e.at.X(), e.at.Y(), e.at.Z()};
    };
    for (auto& s : p.paths) {
        json v{{"name", s.name.toStdString()}, {"diameter", s.diameter}, {"use", int(s.use)}};
        if (s.sketch.isNull()) {
            v["from"] = end(s.from);
            v["to"] = end(s.to);
        } else {
            v["sketch"] = key(s.sketch);
            v["line"] = s.line;
        }
        j["paths"].push_back(v);
    }
    for (auto [wire, rule] : p.rules.asKeyValueRange())
        j["rules"][key(wire)] = int(rule);
    for (auto [wire, way] : p.courses.asKeyValueRange()) {
        auto& steps = j["courses"][key(wire)] = json::array();
        for (auto& step : way)
            steps.push_back({step.name.toStdString(), step.from, step.to});
    }
    return j;
}

std::shared_ptr<const PreparedPaths> readPaths(const json& j) {
    auto p = std::make_shared<PreparedPaths>();
    p->penalty = j.at("penalty");
    if (j.contains("reach"))
        p->reach = j.at("reach").get<double>();
    auto end = [](const json& v) {
        if (v.is_string())
            return PathEnd{{}, idOf(v)};
        return PathEnd{gp_Pnt(v.at(0), v.at(1), v.at(2)), {}};
    };
    for (auto& v : j.at("paths")) {
        auto& s = p->paths.emplace_back();
        s.name = QString::fromStdString(v.at("name").get<std::string>());
        s.diameter = v.at("diameter");
        s.use = mode(v.at("use"));
        if (v.contains("sketch")) {
            s.sketch = idOf(v.at("sketch"));
            s.line = v.at("line");
        } else {
            s.from = end(v.at("from"));
            s.to = end(v.at("to"));
        }
    }
    if (j.contains("rules"))
        for (auto& [wire, rule] : j.at("rules").items())
            p->rules[idOf(wire)] = mode(rule);
    if (j.contains("courses"))
        for (auto& [wire, way] : j.at("courses").items()) {
            auto& steps = p->courses[idOf(wire)];
            for (auto& step : way) {
                double a = step.at(1), b = step.at(2);
                if (!(a >= 0 && a <= 1 && b >= 0 && b <= 1 && a != b))
                    refuse(QObject::tr("Check the saved path fractions."));
                steps.append({QString::fromStdString(step.at(0).get<std::string>()), a, b});
            }
        }
    return p;
}
} // namespace bl::doc
