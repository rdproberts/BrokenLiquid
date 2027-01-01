#include "drawing/HarnessArrange.h"

#include <QObject>
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <numbers>
#include <queue>
#include <set>
#include <stdexcept>

namespace bl::drawing {
namespace {
using namespace route::flat;
using json = nlohmann::json;
constexpr double pi = std::numbers::pi;
using Run = HarnessPicture::Run;
[[noreturn]] void refuse(const QString& why) {
    throw std::invalid_argument(why.toStdString());
}

const std::string& start(const Run& run) {
    return run.reverse ? run.to : run.from;
}
const std::string& stop(const Run& run) {
    return run.reverse ? run.from : run.to;
}

double direction(const Run& run, const Arrangement& a) {
    return run.reverse ? a.angle + pi + (a.bend ? a.bend->turn : 0.) : a.angle;
}

double snapAngle(const HarnessPicture& p, double angle) {
    const double step = pi / 12;
    double best = std::round(angle / step) * step;
    for (const auto& [id, a] : p.angles) {
        const double delta = std::remainder(angle - a.angle, pi);
        if (std::abs(delta) < std::abs(best - angle))
            best = angle - delta;
    }
    return best;
}

using Distances = std::map<std::string, double>;
Distances distances(const HarnessPicture& p, const std::string& from) {
    using Entry = std::pair<double, std::string>;
    std::map<std::string, std::vector<Entry>> adjacent;
    for (const auto& [id, e] : p.runs) {
        adjacent[e.from].emplace_back(e.length, e.to);
        adjacent[e.to].emplace_back(e.length, e.from);
    }
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> todo;
    todo.emplace(0, from);
    Distances reached;
    while (!todo.empty()) {
        auto [d, node] = todo.top();
        todo.pop();
        if (!reached.emplace(node, d).second)
            continue;
        for (const auto& [length, next] : adjacent[node])
            if (!reached.contains(next))
                todo.emplace(d + length, next);
    }
    return reached;
}
} // namespace

// Keep existing line names when a fresh search gave new ids to the
// same pin, junction or run. Never guess between duplicate signatures.
void keepHarnessNames(HarnessDiagram& d, const HarnessPicture& before) {
    auto& g = d.graph;
    if (before.nodes.empty())
        return;
    std::map<std::string, std::string> match, old;
    std::map<std::string, int> counts;
    for (auto& [id, node] : before.nodes)
        if (!node.identity.empty()) {
            if (old.contains(node.identity))
                old[node.identity].clear();
            else
                old[node.identity] = id;
        }
    for (auto& [id, signature] : d.identities)
        ++counts[signature];
    for (const auto& [id, n] : g.nodes) {
        match[id] = id;
        if (before.nodes.contains(id))
            continue;
        auto sig = d.identities.find(id);
        if (sig == d.identities.end() || counts[sig->second] != 1)
            continue;
        auto prior = old[sig->second];
        if (!prior.empty() && !g.nodes.contains(prior))
            match[id] = prior;
    }
    auto rename = [&](auto& table) {
        auto entries = std::move(table);
        table.clear();
        for (auto& [id, item] : entries)
            if (match.contains(id))
                table[match.at(id)] = std::move(item);
    };
    rename(g.nodes);
    rename(d.names);
    rename(d.identities);
    for (auto& n : g.trunk)
        n = match.at(n);
    auto segments = std::move(g.segments);
    g.segments.clear();
    for (auto& [id, e] : segments) {
        e.from = match.at(e.from);
        e.to = match.at(e.to);
        auto key = id;
        if (!before.runs.contains(id)) {
            std::string found;
            for (const auto& [name, r] : before.runs) {
                if (segments.contains(name) || g.segments.contains(name))
                    continue;
                if ((r.from == e.from && r.to == e.to) || (r.from == e.to && r.to == e.from)) {
                    if (!found.empty()) {
                        found.clear();
                        break;
                    }
                    found = name;
                }
            }
            if (!found.empty())
                key = found;
        }
        if (auto prior = before.runs.find(key);
            prior != before.runs.end() && prior->second.from == e.to && prior->second.to == e.from) {
            std::swap(e.from, e.to);
            std::swap(e.start, e.end);
        }
        g.segments.emplace(key, e);
    }
    if (!d.warning.isEmpty() && before.trunk.size() > 1) {
        for (size_t i = 1; i < before.trunk.size(); ++i) {
            auto& a = before.trunk[i - 1];
            auto& b = before.trunk[i];
            if (std::ranges::none_of(g.segments, [&](const auto& pair) {
                    const auto& edge = pair.second;
                    return (edge.from == a && edge.to == b) || (edge.to == a && edge.from == b);
                }))
                return;
        }
        g.trunk = before.trunk;
        d.warning.clear();
    }
}

void arrangeHarness(View& view, const HarnessEdit& edit) {
    if (!view.picture || !view.projection)
        refuse(QObject::tr("Choose a harness view with a layout."));
    const auto& p = *view.picture;
    auto edits = std::make_shared<HarnessEdits>(view.harness.edits ? *view.harness.edits : HarnessEdits{});
    using Action = HarnessAction;
    const auto snapped = [&](double x) {
        if (!std::isfinite(x))
            refuse(QObject::tr("Use a finite angle."));
        return edit.snap ? snapAngle(p, x) : x;
    };
    const auto angle = [&](P2 v) { return std::atan2(v.y, v.x) - view.turns * pi / 2; };
    const auto radians = edit.degrees * pi / 180;
    if (edit.action == Action::Again) {
        auto cache = std::make_shared<HarnessPicture>(p);
        if (edit.id.empty()) {
            *edits = {};
            cache->angles.clear();
        } else {
            if (!cache->angles.erase(edit.id))
                refuse(QObject::tr("Pick a branch to arrange again."));
            edits->branches.erase(edit.id);
        }
        view.picture = cache;
    } else if (edit.action == Action::Rotate) {
        if (!p.nodes.contains(edit.id) || p.nodes.at(edit.id).kind != Node::Connector)
            refuse(QObject::tr("Pick a connector to turn."));
        const auto target = view.toSheet(p.nodes.at(edit.id).at);
        edits->rotations[edit.id] = snapped(edit.target ? angle(*edit.target - target) : radians);
    } else {
        std::string id = edit.id;
        bool root = false;
        if (edit.action == Action::Move) {
            if (!edit.target || !p.nodes.contains(id))
                refuse(QObject::tr("Pick a node and its destination."));
            auto it = std::ranges::find_if(
                p.runs, [&](const auto& a) { return stop(a.second) == id && !p.angles.at(a.first).other; });
            if (it == p.runs.end()) {
                root = true;
                it = std::ranges::find_if(p.runs, [&](const auto& a) {
                    return start(a.second) == id && !p.angles.at(a.first).other;
                });
            }
            if (it == p.runs.end())
                refuse(QObject::tr("Choose a node on an uncut branch."));
            id = it->first;
        }
        if (!p.runs.contains(id) || p.angles.at(id).other)
            refuse(QObject::tr("Pick a branch which has no loop cut."));
        const auto& run = p.runs.at(id);
        const auto& parent = start(run);
        const auto& child = stop(run);
        const auto a = p.nodes.at(parent).at, b = p.nodes.at(child).at;
        auto held = p.angles.at(id);
        const auto turn = [&](const std::string& branch, double delta) {
            std::vector<std::string> todo{branch};
            std::set<std::string> seen;
            while (!todo.empty()) {
                auto name = todo.back();
                todo.pop_back();
                if (!seen.insert(name).second)
                    continue;
                const auto& runHere = p.runs.at(name);
                auto next = p.angles.at(name);
                next.angle += delta;
                edits->branches[name] = next;
                for (auto& [key, edge] : p.runs)
                    if (start(edge) == stop(runHere) && !p.angles.at(key).other)
                        todo.push_back(key);
            }
        };
        if (edit.action == Action::Flip) {
            // Reverse the angular order of the drops. Where the trunk carries
            // on past several drops it stays in place.
            std::vector<std::pair<double, std::string>> fan;
            for (const auto& [name, other] : p.runs) {
                if (start(other) == parent && !p.angles.at(name).other)
                    fan.emplace_back(std::remainder(direction(other, p.angles.at(name)), 2 * pi), name);
            }
            if (fan.size() < 2)
                refuse(QObject::tr("Pick one of two branches leaving a junction."));
            if (fan.size() > 2)
                std::erase_if(fan, [&](auto& spoke) {
                    return std::ranges::find(p.trunk, stop(p.runs.at(spoke.second))) != p.trunk.end();
                });
            std::ranges::sort(fan);
            for (size_t i = 0; i < fan.size(); ++i)
                turn(fan[i].second, fan[fan.size() - i - 1].first - fan[i].first);
        } else if (edit.action == Action::Bend) {
            double fraction = edit.fraction, bend = radians;
            if (edit.target) {
                auto elbow = view.fromSheet(*edit.target);
                auto first = elbow - a, second = b - elbow;
                const double total = sketch::length(first) + sketch::length(second);
                fraction = sketch::length(first) / total;
                const auto begin = snapped(angle(first));
                bend = std::remainder(snapped(angle(second)) - begin, 2 * pi);
                held.angle = run.reverse ? begin + bend + pi : begin;
                if (view.harness.compact)
                    held.drawn = total;
            } else {
                if (edit.snap)
                    bend = std::round(bend * 12 / pi) * pi / 12;
                held.angle = direction(run, held) + (run.reverse ? bend + pi : 0.);
            }
            if (!(fraction > 0 && fraction < 1 && std::abs(bend) < pi - 1e-6))
                refuse(QObject::tr("Put the bend between the ends and turn less than 180 degrees."));
            held.bend = Bend{run.reverse ? 1 - fraction : fraction, run.reverse ? -bend : bend};
            edits->branches[id] = held;
        } else if (edit.action == Action::Move) {
            const auto origin = root ? b : a;
            const auto v = view.fromSheet(*edit.target) - origin;
            if (sketch::length(v) < 1e-6)
                refuse(QObject::tr("Separate the two nodes."));
            const double theta = snapped(angle(v));
            const double t = theta + view.turns * pi / 2;
            const P2 axis{std::cos(t), std::sin(t)};
            held.angle += theta + (root ? pi : 0.) - angle(b - a);
            const double chord = sketch::length(b - a);
            if (chord < 1e-6)
                refuse(QObject::tr("Straighten the branch first."));
            double reach = chord;
            if (view.harness.compact) {
                reach = sketch::length(v);
                if (edit.snap) {
                    double best = 1.5 / view.drawnScale;
                    const auto align = [&](double x, double direction) {
                        if (std::abs(direction) < 1e-6)
                            return;
                        const double wanted = x / direction;
                        const double miss = std::abs(wanted - sketch::length(v));
                        if (wanted > 1e-6 && miss < best) {
                            reach = wanted;
                            best = miss;
                        }
                    };
                    for (const auto& [key, n] : p.nodes) {
                        if (key == parent || key == child)
                            continue;
                        align(n.at.x - origin.x, axis.x);
                        align(n.at.y - origin.y, axis.y);
                    }
                }
                held.drawn = run.drawn * reach / chord;
            }
            if (root)
                view.at = view.at + (b - a + axis * reach) * view.drawnScale;
            edits->branches[id] = held;
        } else {
            const double at = edit.target ? angle(view.fromSheet(*edit.target) - a) : radians;
            turn(id, snapped(at) - direction(run, held));
        }
    }
    view.harness.edits = edits;
}

std::optional<double> harnessDistance(const HarnessPicture& p, std::string from, std::string to) {
    const auto d = distances(p, from);
    if (!d.contains(to) || from == to)
        return {};
    return d.at(to);
}

std::vector<Annotation> harnessDimensions(const View& view, const std::string& from, const std::string& to,
                                          double tolerance, bool overall, std::span<const Annotation> there) {
    if (!view.picture || !std::isfinite(tolerance) || tolerance < 0)
        refuse(QObject::tr("Choose a harness view and a non-negative tolerance in mm."));
    const auto& p = *view.picture;
    std::vector<Annotation> out;
    std::set<std::pair<std::string, std::string>> made;
    for (const auto& n : there) {
        const auto &a = n.anchors[0].harnessLine, &b = n.anchors[1].harnessLine;
        if (n.view == view.id && a.starts_with("centre/") && b.starts_with("centre/"))
            made.insert(std::minmax(a.substr(7), b.substr(7)));
    }
    const auto add = [&](const std::string& a, const std::string& b) {
        if (!made.emplace(std::min(a, b), std::max(a, b)).second)
            return;
        auto& n = out.emplace_back();
        n.view = view.id;
        n.dimension = DimensionType::Aligned;
        n.anchors[0].kind = n.anchors[1].kind = Anchor::Kind::Harness;
        n.anchors[0].harnessLine = "centre/" + a;
        n.anchors[1].harnessLine = "centre/" + b;
        if (tolerance > 0)
            n.tolerance = {Tolerance::Kind::Symmetric, tolerance};
        const P2 u = sketch::normalized(p.nodes.at(b).at - p.nodes.at(a).at);
        n.place = sketch::perpendicular(u) * 12;
    };
    if (!from.empty() || !to.empty()) {
        if (!harnessDistance(p, from, to))
            refuse(QObject::tr("Pick two different nodes of one harness."));
        add(from, to);
        if (out.empty())
            refuse(QObject::tr("There is a dimension between these two already."));
    } else {
        for (const auto& [id, r] : p.runs)
            add(r.from, r.to);
        if (overall) {
            std::set<std::string> seen;
            for (const auto& [id, node] : p.nodes) {
                if (seen.contains(id))
                    continue;
                auto group = distances(p, id);
                std::string a, b;
                double longest = 0;
                for (const auto& [key, d] : group) {
                    seen.insert(key);
                    for (const auto& [end, length] : distances(p, key))
                        if (length > longest) {
                            longest = length;
                            a = key;
                            b = end;
                        }
                }
                if (longest > 0)
                    add(a, b);
            }
        }
    }
    return out;
}

std::vector<QUuid> lengthsOf(const Sheet& sheet, const QUuid& view) {
    std::vector<QUuid> out;
    for (const auto& n : sheet.annotations)
        if (n.view == view && n.dimension == DimensionType::Aligned && n.anchors[0].harnessLine.starts_with("centre/") &&
            n.anchors[1].harnessLine.starts_with("centre/"))
            out.push_back(n.id);
    return out;
}

void turnDimensions(Sheet& sheet, const QUuid& view, const HarnessPicture& before, const HarnessPicture& after) {
    const auto span = [](const HarnessPicture& p, const Annotation& n) -> std::optional<P2> {
        P2 at[2];
        for (int i : {0, 1}) {
            const auto& name = n.anchors[i].harnessLine;
            const auto node = name.starts_with("centre/") ? p.nodes.find(name.substr(7)) : p.nodes.end();
            if (node == p.nodes.end())
                return {};
            at[i] = node->second.at;
        }
        const P2 v = at[1] - at[0];
        return sketch::length(v) > 1e-9 ? std::optional(v) : std::nullopt;
    };
    for (auto& n : sheet.annotations) {
        if (n.view != view || n.dimension != DimensionType::Aligned)
            continue;
        const auto a = span(before, n), b = span(after, n);
        if (!a || !b)
            continue;
        const double turn = std::atan2(sketch::cross(*a, *b), sketch::dot(*a, *b));
        if (std::abs(turn) > 1e-9)
            n.place = {n.place.x * std::cos(turn) - n.place.y * std::sin(turn),
                       n.place.x * std::sin(turn) + n.place.y * std::cos(turn)};
    }
}

json editsJson(const HarnessEdits& edits) {
    json j = {{"turns", edits.rotations}};
    for (const auto& [id, a] : edits.branches) {
        auto& v = j["runs"][id];
        v["angle"] = a.angle;
        if (a.drawn)
            v["drawn"] = *a.drawn;
        if (a.bend)
            v["bend"] = {a.bend->fraction, a.bend->turn};
    }
    return j;
}
std::shared_ptr<const HarnessEdits> readEdits(const json& j) {
    auto edits = std::make_shared<HarnessEdits>();
    j.at("turns").get_to(edits->rotations);
    if (j.contains("runs"))
        for (auto& [id, v] : j.at("runs").items()) {
            auto& a = edits->branches[id];
            a.angle = v.at("angle");
            if (v.contains("drawn"))
                a.drawn = v.at("drawn").get<double>();
            if (v.contains("bend"))
                a.bend = Bend{v.at("bend").at(0), v.at("bend").at(1)};
        }
    return edits;
}
} // namespace bl::drawing
