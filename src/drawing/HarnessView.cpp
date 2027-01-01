#include "drawing/HarnessView.h"
#include "drawing/HarnessArrange.h"

#include "doc/Route.h"
#include "drawing/Annotations.h"
#include "route/Path.h"

#include <QDateTime>
#include <QFileInfo>
#include <QObject>
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <set>

namespace bl::drawing {
namespace {
namespace flat = route::flat;
using nlohmann::json;
QString written(double mm, const DrawingModel& model) {
    return lengthText(mm, model) + (model.units.system == UnitSystem::Inch ? " in" : " mm");
}
std::string key(QUuid id) {
    return id.toString(QUuid::WithoutBraces).toStdString();
}
[[noreturn]] void refuse(const QString& why) {
    throw std::invalid_argument(why.toStdString());
}

// Separate pin pairs in one route may have no shared trunk. Stack their drawings.
std::vector<flat::Harness> groups(const flat::Harness& graph) {
    std::vector<flat::Harness> result;
    auto remaining = graph.segments;
    while (!remaining.empty()) {
        auto& g = result.emplace_back();
        g.trunk = result.size() == 1 ? graph.trunk : std::vector<std::string>{};
        if (g.trunk.empty()) {
            auto& first = remaining.begin()->second;
            g.trunk = {first.from, first.to};
        }
        g.nodes[g.trunk.front()] = graph.nodes.at(g.trunk.front());
        size_t last;
        do {
            last = remaining.size();
            std::erase_if(remaining, [&](const auto& pair) {
                auto& e = pair.second;
                if (!g.nodes.contains(e.from) && !g.nodes.contains(e.to))
                    return false;
                g.nodes[e.from] = graph.nodes.at(e.from);
                g.nodes[e.to] = graph.nodes.at(e.to);
                g.segments.insert(pair);
                return true;
            });
        } while (last != remaining.size());
        if (g.segments.empty())
            refuse(QObject::tr("Choose a trunk on the route."));
    }
    return result;
}
} // namespace

HarnessDiagram harnessDiagram(const doc::Feature& feature, const doc::PartModel& part,
                              const HarnessOptions& options) {
    if (!feature.routed || !feature.route || feature.route->segments.empty())
        refuse(QObject::tr("Build the route in the harness part and save it first."));
    HarnessDiagram out;
    auto& g = out.graph;
    const auto& graph = *feature.route;
    const auto& built = *feature.routed;
    QMap<QUuid, QString> pins;
    // A way may run against its wire: two wires share a run in opposite directions, or an end was pulled out.
    const auto fits = [&](QUuid id, const doc::HarnessEnd& end) {
        const auto node = built.nodes.value(id);
        const auto link = std::ranges::find(part.external, node.link, &doc::ExternalReference::id);
        if (link == part.external.end())
            return 0;
        QList<QUuid> path{link->source};
        for (const auto& step : link->inside)
            path << step.component;
        return path != end.component ? 0 : node.pin != end.number ? 1 : 2;
    };
    if (graph.snapshot)
        for (const auto& w : graph.wires) {
            auto row = graph.snapshot->rows.value(w.id);
            auto way = built.ways.value(w.id);
            if (way.ends.size() < 2)
                continue;
            const auto first = way.ends.front(), last = way.ends.back();
            if (fits(first, row.to) + fits(last, row.from) > fits(first, row.from) + fits(last, row.to))
                std::swap(row.from, row.to);
            pins[first] = row.from.tag + "." + row.from.number;
            pins[last] = row.to.tag + "." + row.to.number;
        }
    auto node = [&](QUuid id) {
        auto name = key(id);
        if (g.nodes.contains(name))
            return name;
        auto& flatNode = g.nodes[name];
        auto n = built.nodes.value(id);
        if (!n.connection.isNull()) {
            auto signature = key(n.connection) + "/" + n.pin.toStdString();
            const auto link = std::ranges::find(part.external, n.link, &doc::ExternalReference::id);
            if (link != part.external.end()) {
                signature += "/" + key(link->source);
                for (const auto& step : link->inside) signature += "/" + key(step.component);
            }
            out.identities[name] = signature;
        } else {
            // Junctions made again by a path search can change id. Identify
            // one by the groups of wires meeting there when that is unique.
            std::vector<std::string> groups;
            for (const auto& segment : graph.segments) {
                if (segment.nodes.empty() || (segment.nodes.front() != id && segment.nodes.back() != id)) continue;
                std::vector<std::string> wires;
                for (auto w : segment.wires) wires.push_back(key(w));
                std::ranges::sort(wires);
                std::string side;
                for (auto& w : wires) side += w;
                if (n.kind == doc::RouteNode::Kind::Free)
                    side += segment.nodes.front() == id ? "/first" : "/last";
                groups.push_back(side);
            }
            std::ranges::sort(groups);
            auto& signature = out.identities[name];
            signature = std::to_string(int(n.kind));
            for (auto& side : groups) signature += "/" + side;
        }
        using K = doc::RouteNode::Kind;
        QString caption;
        switch (n.kind) {
        case K::Pin: {
            flatNode.kind = flat::Node::Connector;
            caption = pins.value(id);
            if (caption.isEmpty()) {
                const auto* f = part.feature(n.connection);
                caption = f ? f->name : n.pinName;
                if (!n.pin.isEmpty())
                    caption += (caption.isEmpty() ? "" : ".") + n.pin;
            }
            if (caption.isEmpty())
                caption = QObject::tr("Pin");
            break;
        }
        case K::Clip:
            flatNode.kind = flat::Node::Clip;
            break;
        case K::Splice:
            flatNode.kind = flat::Node::Splice;
            caption = n.spliceKind;
            break;
        case K::Junction:
            flatNode.kind = flat::Node::Junction;
            break;
        case K::Free:
            flatNode.kind = flat::Node::Free;
            break;
        }
        if (!caption.isEmpty())
            out.names[name] = caption;
        return name;
    };
    auto wanted = options.trunk;
    if (std::ranges::find(graph.segments, wanted, &doc::RouteSegment::id) == graph.segments.end()) {
        if (!wanted.isNull())
            out.warning = QObject::tr("The chosen trunk is gone. The first run takes its place.");
        wanted = graph.segments.front().id;
    }
    for (const auto& segment : graph.segments) {
        const auto path = built.paths.value(segment.id);
        if (!path || segment.nodes.size() < 2)
            refuse(QObject::tr("Rebuild the route before laying it out."));
        const bool trunk = segment.id == wanted;
        auto last = segment.nodes.front();
        double from = 0;
        if (trunk)
            g.trunk.push_back(node(last));
        for (size_t i = 1; i < segment.nodes.size(); ++i) {
            auto next = segment.nodes[i];
            auto n = built.nodes.value(next);
            bool end = i + 1 == segment.nodes.size();
            if (!end && n.kind != doc::RouteNode::Kind::Clip)
                continue;
            const auto& p = n.at;
            double to = end ? path->length : path->nearest({p.X(), p.Y(), p.Z()}).distance;
            auto name = key(segment.id);
            if (last != segment.nodes.front())
                name += "/" + key(last);
            g.segments.emplace(name, flat::Segment{node(last), node(next), to - from,
                                                   built.diameters.value(segment.id), path->at(from).tangent,
                                                   -path->at(to).tangent});
            if (trunk)
                g.trunk.push_back(node(next));
            last = next;
            from = to;
        }
    }
    if (options.reverse)
        std::reverse(g.trunk.begin(), g.trunk.end());
    return out;
}

void layHarness(View& view, const DrawingModel& model, const Sheet& sheet, const HarnessDiagram& diagram) {
    auto picture = std::make_shared<HarnessPicture>();
    auto output = std::make_shared<Projection>();
    double scale = view.drawnScale;
    if (!(scale > 0 && std::isfinite(scale)))
        refuse(QObject::tr("Choose a positive scale."));
    const double unit = 1 / scale;
    const auto rotate = [&](P2 v) {
        for (int i = 0; i < view.turns; ++i)
            v = {-v.y, v.x};
        return v;
    };
    picture->trunk = diagram.graph.trunk;
    auto parts = groups(diagram.graph);
    if (parts.empty())
        refuse(QObject::tr("The harness has no runs to draw."));
    flat::Options options;
    if (view.picture) {
        options.saved = view.picture->angles;
        if (view.harness.compact && view.picture->basis.options.compact)
            for (auto& [id, a] : options.saved) {
                auto old = view.picture->runs.find(id);
                auto next = diagram.graph.segments.find(id);
                if (old != view.picture->runs.end() && next != diagram.graph.segments.end() &&
                    old->second.length == next->second.length && old->second.drawn > 0)
                    a.drawn = old->second.drawn;
                else
                    a.drawn.reset();
            }
    }
    const auto edits = view.harness.edits;
    if (edits)
        for (auto& [id, branch] : edits->branches) options.saved[id] = branch;
    const auto facing = [&](const std::string& id) {
        if (!edits || !edits->rotations.contains(id)) return 0.;
        return edits->rotations.at(id);
    };
    options.gap = unit;
    if (view.harness.compact) {
        // Inside the border, above the title block and below the zone letters.
        flat::Point room{(sheet.width() - 42) * unit, (sheet.height() - 92) * unit};
        if (view.turns % 2)
            std::swap(room.x(), room.y());
        room.y() = (room.y() + 10 * unit) / parts.size() - 10 * unit;
        options.page = room;
    }
    auto line = [&](std::string name, P2 a, P2 b, double length = 0.) {
        auto c = Curve2::line(a, b);
        output->box.add(c.box());
        output->lines.push_back({LineKind::Visible, c});
        picture->lines.push_back({std::move(name), length});
    };
    std::vector<Box2> reserved;
    auto label = [&](P2 at, const QString& text, P2 normal, double gap) {
        const double half = (1 + text.size()) * unit;
        gap += .5 * unit + 2 * unit * std::abs(normal.y) + (half - unit) * std::abs(normal.x); // it is never turned: beside a slope its corner is nearest
        for (int i = 0; i < 16; ++i) {
            double d = gap + 4 * (i / 2) * unit;
            P2 c = at + normal * (i % 2 ? -d : d);
            Box2 box{c.x - half, c.y - 2 * unit, c.x + half, c.y + 2 * unit};
            if (i < 15 && std::ranges::any_of(reserved, [&](auto& b) { return b.overlaps(box); }))
                continue;
            reserved.push_back(box);
            output->box.add(box);
            picture->labels.push_back({c - P2{0, 1.25 * unit}, text});
            break;
        }
    };
    double y = 0;
    int cut = 0;
    for (auto& g : parts) {
        for (auto& [id, n] : g.nodes) {
            if (n.size.isZero()) {
                double w = n.kind == flat::Node::Connector ? 9 : n.kind == flat::Node::Splice ? 6 : 3;
                n.size = flat::Point(w, n.kind == flat::Node::Connector ? 5 : 3) * unit;
            }
        }
        auto clear = g;
        for (auto& [id, n] : clear.nodes) {
            const auto angle = facing(id);
            const double co = std::abs(std::cos(angle)), si = std::abs(std::sin(angle));
            n.size = flat::Point{n.size.x() * co + n.size.y() * si, n.size.y() * co + n.size.x() * si};
        }
        flat::Layout layout;
        try {
            layout = flat::flatten(clear, options);
        } catch (const std::runtime_error&) {
            // After a length change a neighbour may need room. Release
            // automatic choices first, keeping the user's edits fixed.
            auto retry = options;
            retry.saved.clear();
            if (edits) retry.saved = edits->branches;
            layout = flat::flatten(clear, retry);
        }
        picture->angles.insert(layout.arrangement.begin(), layout.arrangement.end());
        if (&g != &parts.front())
            y -= layout.high.y();
        auto at = [&](const flat::Point& p) { return rotate({p.x(), p.y() + y}); };
        std::map<std::string, QString> marks;
        for (auto& [id, n] : g.nodes) {
            auto c = at(layout.positions.at(id));
            const auto& box = clear.nodes.at(id).size;
            double x = box.x() / 2, h = box.y() / 2;
            auto& node = picture->nodes[id];
            node.at = c;
            node.kind = n.kind;
            if (diagram.identities.contains(id)) node.identity = diagram.identities.at(id);
            if (view.turns % 2)
                std::swap(x, h);
            reserved.push_back({c.x - x, c.y - h, c.x + x, c.y + h});
        }
        for (auto& s : layout.lines) {
            auto& edge = g.segments.at(s.segment);
            std::string id = s.segment;
            bool split = s.to.empty();
            const bool reverse = s.from != edge.from;
            if (split)
                id += "/cut/" + s.from;
            else if (reverse)
                std::ranges::reverse(s.points);
            auto& run = picture->runs[s.segment];
            run.from = edge.from;
            run.to = edge.to;
            run.length = edge.length;
            run.reverse = reverse;
            const double half = view.harness.single ? 0 : edge.diameter / 2;
            P2 normal, b, caption, join;
            if (s.points.size() == 3 && half > 0) {
                const auto u = sketch::perpendicular(sketch::normalized(at(s.points[1]) - at(s.points[0])));
                const auto v = sketch::perpendicular(sketch::normalized(at(s.points[2]) - at(s.points[1])));
                join = (u + v) * (half / std::max(1e-6, 1 + sketch::dot(u, v)));
            }
            double longest = 0;
            for (size_t k = 1; k < s.points.size(); ++k) {
                const auto a = at(s.points[k-1]);
                b = at(s.points[k]);
                const auto leg = sketch::length(b - a);
                run.drawn += leg;
                const auto perpendicular = sketch::perpendicular(sketch::normalized(b - a));
                if (leg > longest) {
                    longest = leg;
                    caption = (a + b) * .5;
                    normal = perpendicular;
                }
                auto shift = perpendicular * half;
                const auto name = k == 1 ? id : id + "/leg";
                const auto left = k == 1 ? shift : join;
                const auto right = k+1 == s.points.size() ? shift : join;
                line(name, a + left, b + right, s.length);
                if (half > 0) line(name + "/side", a - left, b - right, s.length);
            }
            if (split) {
                auto& mark = marks[s.segment];
                if (mark.isEmpty())
                    mark = QObject::tr("Cut %1").arg(++cut);
                line(id + "/end", b - normal * (half + unit), b + normal * (half + unit));
                label(b, mark, normal, half);
            }
            if (view.harness.compact)
                label(caption, written(s.length, model), normal, half);
        }
        for (auto& [id, n] : g.nodes) {
            auto c = at(layout.positions.at(id));
            auto side = [&](int i, P2 a, P2 b) {
                const auto turned = [&](P2 v) {
                    auto angle = facing(id);
                    return rotate({v.x * std::cos(angle) - v.y * std::sin(angle), v.y * std::cos(angle) + v.x * std::sin(angle)});
                };
                line("node/" + id + "/" + std::to_string(i), c + turned(a), c + turned(b));
            };
            double x = n.size.x() / 2, h = n.size.y() / 2;
            if (n.kind == flat::Node::Junction || n.kind == flat::Node::Free) {
                side(0, {-x, 0}, {0, h});
                side(1, {0, h}, {x, 0});
                side(2, {x, 0}, {0, -h});
                side(3, {0, -h}, {-x, 0});
            } else {
                side(0, {-x, -h}, {x, -h});
                side(1, {x, -h}, {x, h});
                side(2, {x, h}, {-x, h});
                side(3, {-x, h}, {-x, -h});
                if (n.kind == flat::Node::Clip || n.kind == flat::Node::Splice)
                    side(4, {-x, -h}, {x, h});
                if (n.kind == flat::Node::Splice)
                    side(5, {-x, h}, {x, -h});
            }
            auto it = diagram.names.find(id);
            if (it != diagram.names.end())
                label(c, it->second, {0, 1}, view.turns % 2 ? x : h);
            else if (n.kind == flat::Node::Connector)
                label(c, QString::fromStdString(id), {0, 1}, view.turns % 2 ? x : h);
        }
        y += layout.low.y() - 10 * unit;
    }
    // Keep the original origin when a branch changes length. A new bounding
    // box must not pull every other connector across the sheet.
    picture->origin = view.picture ? view.picture->origin : output->box.middle();
    auto offset = picture->origin * -1;
    for (auto& l : output->lines)
        l.curve = l.curve.placed(1, offset);
    for (auto& [id, node] : picture->nodes) node.at = node.at + offset;
    for (auto& text : picture->labels)
        text.at = text.at + offset;
    output->box = output->box.moved(offset);
    picture->modified = QFileInfo(view.file).lastModified().toMSecsSinceEpoch();
    picture->warning = diagram.warning;
    view.projection = std::move(output);
    view.picture = std::move(picture);
}

void rebuildHarness(View& view, const DrawingModel& model, const Sheet& sheet) {
    const HarnessPicture::Basis basis{view.part,       view.harness,  view.turns,        view.drawnScale,
                                      sheet.width(), sheet.height(), written(1, model)};
    const auto warn = [&](const QString& why) {
        view.state = ViewState::Warning;
        view.message = why;
    };
    if (view.projection && view.picture && view.picture->basis == basis) {
        if (!view.picture->warning.isEmpty())
            warn(view.picture->warning);
        return;
    }
    try {
        auto* f = view.part->feature(view.harness.feature);
        if (!f)
            refuse(QObject::tr("The route is gone. Choose a route in the harness part."));
        auto diagram = harnessDiagram(*f, *view.part, view.harness);
        if (view.picture) keepHarnessNames(diagram, *view.picture);
        auto old = view.picture ? view.picture->modified : 0;
        layHarness(view, model, sheet, diagram);
        auto picture = std::make_shared<HarnessPicture>(*view.picture);
        picture->basis = basis;
        view.picture = picture;
        if (view.state == ViewState::Failed) {
            view.state = ViewState::Ok;
            view.message.clear();
        }
        if (!picture->warning.isEmpty())
            warn(picture->warning);
        else if (old > 0 && picture->modified > old)
            warn(QObject::tr("The harness part is newer. Check the updated layout."));
    } catch (const std::exception& e) {
        view.state = ViewState::Failed;
        view.message = QObject::tr("Cannot lay out the harness. %1").arg(QString::fromUtf8(e.what()));
        view.projection.reset();
    }
}

json pictureJson(const HarnessPicture& p) {
    json j{{"origin", {p.origin.x, p.origin.y}}, {"modified", p.modified}, {"trunk", p.trunk}};
    for (auto& l : p.lines)
        j["lines"].push_back({l.name, l.length});
    for (auto& t : p.labels)
        j["labels"].push_back({t.at.x, t.at.y, t.text.toStdString()});
    for (auto& [id, n] : p.nodes) j["nodes"][id] = {n.at.x, n.at.y, int(n.kind), n.identity};
    for (auto& [id, r] : p.runs) j["runs"][id] = {r.from, r.to, r.length, r.drawn, r.reverse};
    for (auto& [name, a] : p.angles) {
        json angle{a.angle};
        if (a.other)
            angle.push_back(*a.other);
        if (a.bend) j["bends"][name] = {a.bend->fraction, a.bend->turn};
        j["angles"][name] = angle;
    }
    return j;
}
std::shared_ptr<const HarnessPicture> readPicture(const json& j, size_t lines) {
    auto p = std::make_shared<HarnessPicture>();
    p->origin = {j.at("origin").at(0), j.at("origin").at(1)};
    p->modified = j.at("modified");
    if (j.contains("trunk")) j.at("trunk").get_to(p->trunk);
    for (auto& l : j.at("lines"))
        p->lines.push_back({l.at(0).get<std::string>(), l.at(1)});
    if (lines != p->lines.size())
        throw std::runtime_error("Check the saved harness lines.");
    if (j.contains("labels"))
        for (auto& t : j.at("labels"))
            p->labels.push_back({{t.at(0), t.at(1)}, QString::fromStdString(t.at(2).get<std::string>())});
    if (j.contains("nodes"))
        for (auto& [id, n] : j.at("nodes").items()) {
            const auto kind = n.at(2).get<int>();
            if (kind < 0 || kind > flat::Node::Free) throw std::runtime_error("Check the saved node kind.");
            p->nodes[id] = {{n.at(0), n.at(1)}, flat::Node::Kind(kind), n.at(3).get<std::string>()};
        }
    if (j.contains("runs"))
        for (auto& [id, r] : j.at("runs").items())
            p->runs[id] = {r.at(0).get<std::string>(), r.at(1).get<std::string>(), r.at(2), r.at(3), r.at(4)};
    for (auto& [name, entry] : j.at("angles").items()) {
        auto& a = p->angles[name];
        a.angle = entry.at(0);
        if (j.contains("bends") && j.at("bends").contains(name)) {
            auto& bend = j.at("bends").at(name);
            a.bend = flat::Bend{bend.at(0), bend.at(1)};
        }
        if (entry.size() > 1)
            a.other = entry.at(1).get<double>();
    }
    for (const auto& [id, r] : p->runs)
        if (!p->nodes.contains(r.from) || !p->nodes.contains(r.to) || !p->angles.contains(id) || r.length <= 0 || r.drawn <= 0)
            throw std::runtime_error("Check the ends and lengths of the saved harness runs.");
    return p;
}
} // namespace bl::drawing
