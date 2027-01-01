#include "doc/Route.h"
#include "doc/RouteBranches.h"

#include "doc/Rebuild.h"
#include "doc/Document.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"
#include "route/Bundle.h"
#include "route/Path.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Geom_BezierCurve.hxx>
#include <TopExp_Explorer.hxx>
#include <QSet>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>

#include <QObject>

#include <algorithm>
#include <map>
#include <numbers>

namespace bl::doc {
namespace {

gp_Pnt point(const route::Vector& p) { return {p.x(), p.y(), p.z()}; }
gp_Dir direction(const route::Vector& v) { return {v.x(), v.y(), v.z()}; }

TopoDS_Edge edgeOf(const route::Span& span) {
    const auto a = point(span.start), b = point(span.end);
    if (span.kind == route::Span::Line) return BRepBuilderAPI_MakeEdge(a, b);
    if (span.kind == route::Span::Arc) {
        const gp_Ax2 frame(point(span.centre), direction(span.normal), direction(span.start - span.centre));
        return BRepBuilderAPI_MakeEdge(gp_Circ(frame, (span.start - span.centre).norm()), 0, span.angle);
    }
    NCollection_Array1<gp_Pnt> poles(1, 4);
    poles(1) = a;
    poles(2) = point(span.control1);
    poles(3) = point(span.control2);
    poles(4) = b;
    return BRepBuilderAPI_MakeEdge(new Geom_BezierCurve(poles));
}

std::string key(const QUuid& id) { return id.toString(QUuid::WithoutBraces).toStdString(); }

kernel::NamedShape tube(const std::string& prefix, const RouteSegment& segment, const route::Path& path,
                        route::Place offset, double diameter, const RouteWire& wire, BuiltRoute::Finish& finish,
                        double seam = 0) {
    BRepBuilderAPI_MakeWire spine;
    std::vector<std::pair<TopoDS_Edge, std::string>> walls;
    std::map<std::string, int> repeats;
    for (const auto& s : path.spans) {
        spine.Add(edgeOf(s));
        const char* role = s.kind == route::Span::Arc ? "Bend" : s.from == s.to ? "Exit" : "Run";
        auto name = prefix + "/" + role + "/" + key(segment.nodes.at(s.from)) + "/" + key(segment.nodes.at(s.to));
        // Two bends can bound the same run. Count only pieces of that role between those two guides.
        if (int n = ++repeats[name]; n > 1) name += "/" + std::to_string(n);
        walls.emplace_back(spine.Edge(), name);
    }

    auto start = path.at(0);
    gp_Ax2 frame(point(start.point), direction(start.tangent));
    frame.Translate(gp_Vec(frame.XDirection()) * offset.x + gp_Vec(frame.YDirection()) * offset.y);
    if (seam != 0) frame.Rotate(frame.Axis(), seam);
    const gp_Circ circle(frame, diameter / 2);
    BRepBuilderAPI_MakeWire profile;
    std::vector<TopoDS_Edge> arcs;
    if (wire.stripe) {
        constexpr double quarter = std::numbers::pi / 2;
        profile.Add(BRepBuilderAPI_MakeEdge(circle, 0, 3 * quarter));
        arcs.push_back(profile.Edge());
        profile.Add(BRepBuilderAPI_MakeEdge(circle, 3 * quarter, 4 * quarter));
    } else {
        profile.Add(BRepBuilderAPI_MakeEdge(circle));
    }
    arcs.push_back(profile.Edge());
    BRepOffsetAPI_MakePipe pipe(spine.Wire(), BRepBuilderAPI_MakeFace(profile.Wire(), true).Face());
    if (!pipe.IsDone() || !kernel::hasSolid(pipe.Shape()) || !kernel::isValid(pipe.Shape())) return {};

    kernel::NamedShape result;
    result.shape = pipe.Shape();
    finish.colour = wire.colour;
    result.add(TopoDS::Face(pipe.FirstShape()), prefix + "/End/" + key(segment.nodes.front()));
    result.add(TopoDS::Face(pipe.LastShape()), prefix + "/End/" + key(segment.nodes.back()));
    for (const auto& [edge, name] : walls) {
        for (size_t i = 0; i < arcs.size(); ++i) {
            const auto side = pipe.Generated(edge, arcs[i]);
            if (side.IsNull() || side.ShapeType() != TopAbs_FACE) return {};
            const auto label = i ? name + "/Stripe" : name;
            result.add(TopoDS::Face(side), label);
            if (i) finish.stripes.emplace_back(kernel::FaceRef{label, {}}, *wire.stripe);
        }
    }
    kernel::orientAsInShape(result);
    return result;
}

// A run or a sleeve of a harness, with the nodes where it meets others.
struct Piece {
    kernel::NamedShape solid;
    std::vector<QUuid> ends;
    std::string name;
};

// One solid of all, each piece added to what it touches. A union can drop a part of what it was given and still
// make a valid solid (it did with pieces that lay apart), so what comes out is held against what went in.
kernel::NamedShape joined(std::vector<Piece> pieces, std::string& why) {
    std::vector<std::string> names;
    for (const auto& piece : pieces) names.push_back(piece.name);
    auto solid = std::move(pieces.front().solid);
    std::vector<QUuid> reached = pieces.front().ends;
    pieces.erase(pieces.begin());
    double volume = kernel::shapeVolume(solid.shape);
    while (!pieces.empty()) {
        const auto next = std::ranges::find_if(pieces, [&](const Piece& piece) {
            return std::ranges::any_of(piece.ends, [&](QUuid id) { return std::ranges::find(reached, id) != reached.end(); });
        });
        if (next == pieces.end()) {
            why = "Join all the runs into one harness.";
            return {};
        }
        const double least = std::max(volume, kernel::shapeVolume(next->solid.shape)) * (1 - 1e-6);
        kernel::NamedShape both;
        for (const bool simplify : {false, true}) {
            both = kernel::fuse(solid, next->solid, &why, simplify);
            volume = both.isNull() ? 0 : kernel::shapeVolume(both.shape);
            if (volume >= least) break;
        }
        if (volume < least) {
            if (why.empty()) why = "The runs could not be joined.";
            return {};
        }
        solid = std::move(both);
        reached.insert(reached.end(), next->ends.begin(), next->ends.end());
        pieces.erase(next);
    }
    TopExp_Explorer solids(solid.shape, TopAbs_SOLID);
    if (solids.More()) solids.Next();
    const bool whole = std::ranges::all_of(names, [&](const std::string& name) {
        return std::ranges::any_of(solid.faces, [&](const auto& face) { return face.second.starts_with(name); });
    });
    if (solids.More() || !whole || !kernel::isValid(solid.shape)) {
        why = "The runs could not be joined into one solid.";
        return {};
    }
    return solid;
}

// The runs and the sleeves of a harness as one solid.
kernel::NamedShape harness(const std::string& prefix, const RouteGraph& graph, const BuiltRoute& built, const RouteAxes& axes,
                           const QMap<QUuid, double>& sleeves, std::string& why) {
    // Two equal wires leave a junction as one and the same cylinder before they part. The union of those fails for
    // one harness in a hundred, and then does not with the seams of the tubes elsewhere.
    for (const double turn : {0., .7, 1.9, 2.6}) {
        std::vector<Piece> pieces;
        for (const auto& segment : graph.segments) {
            const auto name = prefix + key(segment.id);
            BuiltRoute::Finish finish;
            auto run = tube(name, segment, *built.paths.value(segment.id), {}, built.diameters.value(segment.id), {}, finish,
                            turn * double(pieces.size() + 1));
            if (run.isNull()) {
                why = "Spread the guides apart to fit the bend.";
                return {};
            }
            pieces.push_back({std::move(run), {segment.nodes.front(), segment.nodes.back()}, name});
        }
        for (auto it = sleeves.cbegin(); it != sleeves.cend(); ++it) {
            const auto node = built.nodes.value(it.key());
            const auto axis = axes.lowerBound({node.id, QUuid()}).value();
            const auto start = node.at.Translated(gp_Vec(axis) * (-node.spliceLength / 2));
            BRepPrimAPI_MakeCylinder sleeve(gp_Ax2(start, axis), it.value() / 2, node.spliceLength);
            const auto name = prefix + "Splice/" + key(node.id);
            // In front of the runs it joins: those do not touch each other.
            pieces.insert(pieces.begin(), {kernel::namedImport(sleeve.Shape(), name), {node.id}, name});
        }
        std::string fault;
        auto solid = joined(std::move(pieces), fault);
        if (!solid.isNull()) return solid;
        if (why.empty()) why = fault;
    }
    return {};
}

// The wire beyond what the path shows: into the connector, or to the middle of the splice where the next one meets it.
double insertion(const RouteNode& node) {
    return node.kind == RouteNode::Kind::Splice ? node.spliceLength / 2 : node.allowance;
}

} // namespace

QString locateRouteNode(RouteNode& node, const std::vector<BuiltConnection>& connections,
                        const gp_Trsf& placement) {
    const auto c = std::ranges::find(connections, node.connection, &BuiltConnection::id);
    if (c == connections.end() || (c->kind == ConnectionKind::Clip) != (node.kind == RouteNode::Kind::Clip)) {
        return QObject::tr("The route cannot find its connection point or clip. Choose it again.");
    }
    auto at = c->axes.Location();
    if (c->kind == ConnectionKind::Pins) {
        const auto pin = std::ranges::find(c->pins, node.pin, &BuiltPin::number);
        if (pin == c->pins.end()) return QObject::tr("Choose an existing pin instead of %1.").arg(node.pin);
        at = pin->at;
        node.pinName = pin->name;
    }
    node.at = at.Transformed(placement);
    node.direction = c->axes.Direction().Transformed(placement);
    node.straight = c->straight;
    node.allowance = c->allowance;
    return {};
}

route::Cut cutOf(const RouteWire& wire, const RouteDefaults* defaults, double start, double end) {
    route::Cut cut{.start = start, .end = end};
    if (defaults) {
        cut.apply(defaults->snapshot);
        cut.apply(defaults->harness);
    }
    cut.apply(wire.cut);
    return cut;
}

double requiredBend(const RouteWire& wire, const route::Cut& cut) { return cut.moving ? wire.movingBend : wire.fixedBend; }

TopoDS_Shape cableShape(const RouteSegment& segment, const route::Path& path, const RouteWire& wire) {
    BuiltRoute::Finish finish;
    return tube("Cable", segment, path, {}, wire.diameter, wire, finish).shape;
}

void buildRoute(Feature& f, BuildState& state, const RouteDefaults* defaults, bool pathsOnly) {
    const auto error = [&](const QString& why) {
        f.state = FeatureState::Error;
        f.message = why;
    };
    if (!f.route || f.route->segments.empty()) return error(QObject::tr("Give the route two ends."));
    const auto& graph = *f.route;
    auto built = std::make_shared<BuiltRoute>();
    for (auto node : graph.nodes) {
        if (!node.connection.isNull() && node.link.isNull()) {
            if (auto why = locateRouteNode(node, state.connections); !why.isEmpty()) {
                if (!graph.prepared || node.kind != RouteNode::Kind::Clip || !node.direction)
                    return error(why);
                f.state = FeatureState::Warning;
                f.message = QObject::tr("A clip is missing. Showing its last routed position. Use Route Along Paths again.");
            }
        }
        built->nodes.insert(node.id, node);
    }
    const auto axes = traceBranches(graph, *built);
    const bool branched = !axes.isEmpty();
    QMap<QUuid, double> sleeves;
    for (const auto& wire : graph.wires) {
        const auto& ends = built->ways[wire.id].ends;
        auto& cut = built->cuts[wire.id];
        cut.settings = cutOf(wire, defaults, insertion(built->nodes.value(ends.front())), insertion(built->nodes.value(ends.back())));
        cut.required = requiredBend(wire, cut.settings);
    }
    for (const auto& segment : graph.segments) {
        std::vector<route::Guide> guides;
        for (auto id : segment.nodes) {
            const auto it = built->nodes.constFind(id);
            if (it == built->nodes.cend()) return error(QObject::tr("Choose the missing guide again."));
            const auto& p = it->at;
            route::Guide g{{p.X(), p.Y(), p.Z()}, {}, it->straight};
            if (const auto& d = it->direction) g.direction = route::Vector(d->X(), d->Y(), d->Z());
            const auto axis = axes.constFind({id, segment.id});
            if (axis != axes.cend()) {
                g.direction = route::Vector(axis->X(), axis->Y(), axis->Z());
                if (it->kind == RouteNode::Kind::Splice) {
                    g.point += *g.direction * (it->spliceLength / 2);
                    sleeves[id] = std::max(sleeves.value(id), 0.);
                }
            }
            guides.push_back(g);
        }
        // A wire may go through a clip either way: along its axis, towards the next guide.
        for (size_t i = 1; i + 1 < guides.size(); ++i) {
            if (!guides[i].direction || built->nodes.value(segment.nodes[i]).kind != RouteNode::Kind::Clip) continue;
            const route::Vector on = guides[i + 1].point - guides[i - 1].point;
            if (guides[i].direction->dot(on) < 0) guides[i].direction = -*guides[i].direction;
        }
        std::vector<const RouteWire*> wires;
        std::vector<double> diameters;
        double radius = segment.radius;
        if (segment.wires.empty()) return error(QObject::tr("Choose a wire or cable."));
        for (auto id : segment.wires) {
            auto w = std::ranges::find(graph.wires, id, &RouteWire::id);
            if (w == graph.wires.end() || !(w->diameter > 0)) {
                return error(QObject::tr("Choose a wire with a known outside diameter."));
            }
            wires.push_back(&*w);
            diameters.push_back(w->diameter);
            radius = std::max(radius, built->cuts[id].required);
        }
        const double diameter = route::bundleDiameter(diameters);
        built->diameters.insert(segment.id, diameter);
        for (auto end : {segment.nodes.front(), segment.nodes.back()})
            if (sleeves.contains(end)) sleeves[end] = std::max(sleeves[end], diameter);
        // Even without a data sheet a regular tube needs its radius inside the bend.
        radius = std::max(radius, diameter / 2 + 1e-4);
        const auto style = segment.smooth ? route::Style::Smooth : route::Style::Straight;
        auto path = std::make_shared<route::Path>(route::fit(guides, style, radius));
        built->paths.insert(segment.id, path);
        for (const auto& id : segment.wires) {
            auto& cut = built->cuts[id];
            cut.tightest = std::min(cut.tightest, path->tightest.radius);
            cut.tight |= path->tightest.radius + 1e-9 < std::max(cut.required, segment.radius);
        }
        for (const auto& sample : path->tight)
            built->bends.push_back({segment.id, point(sample.point), sample.radius, radius});
        if (!path->tight.empty()) {
            f.state = FeatureState::Warning;
            f.message = QObject::tr("A bend reaches %1 mm where %2 mm was requested. Move a guide farther away.")
                            .arg(path->tightest.radius).arg(radius);
        }
        if (pathsOnly) continue;
        if (branched) {
            if (graph.individual) return error(QObject::tr("Show the trunk as a bundle before adding branches."));
            continue; // built below, all together
        }
        const auto packing = graph.individual ? route::packed(diameters) : route::Packing{};
        for (size_t i = 0; i < (graph.individual ? wires.size() : 1); ++i) {
            const auto& wire = *wires[i];
            auto name = namingKey(f.id) + "/Route/" + key(segment.id);
            auto id = segment.id;
            if (graph.individual) {
                name += "/" + key(wire.id);
                id = QUuid::createUuidV5(segment.id, wire.id.toRfc4122());
            }
            auto shape = tube(name, segment, *path, graph.individual ? packing.places.at(i) : route::Place{},
                              graph.individual ? wire.diameter : diameter, wire, built->finishes[id]);
            if (shape.isNull()) return error(QObject::tr("The tube cannot follow this path. Spread the guides apart."));
            state.bodies.push_back({id, f.id, std::move(shape)});
        }
    }
    measureBranches(graph, *built);
    for (auto it = built->cuts.begin(); it != built->cuts.end(); ++it) {
        it->length = built->ways.value(it.key()).length;
        it->cutLength = it->settings.length(it->length);
    }
    if (branched && !pathsOnly) {
        // A prepared network can carry several independent trunks. Join each connected set on its own.
        auto remaining = graph.segments;
        while (!remaining.empty()) {
            RouteGraph group;
            QSet<QUuid> reached{remaining.front().nodes.front()};
            const auto count = [&] { return remaining.size(); };
            for (size_t before = count() + 1; count() < before;) {
                before = count();
                std::erase_if(remaining, [&](const RouteSegment& s) {
                    if (!reached.contains(s.nodes.front()) && !reached.contains(s.nodes.back())) return false;
                    group.segments.push_back(s);
                    reached.insert(s.nodes.front());
                    reached.insert(s.nodes.back());
                    return true;
                });
            }
            QMap<QUuid, double> own;
            for (auto id : reached) if (sleeves.contains(id)) own.insert(id, sleeves.value(id));
            std::string why;
            auto solid = harness(namingKey(f.id) + "/Route/", group, *built, axes, own, why);
            if (solid.isNull()) return error(QObject::tr("Move the branch or its guides. %1").arg(QString::fromStdString(why)));
            const auto body = group.segments.front().id;
            auto wire = std::ranges::find(graph.wires, group.segments.front().wires.front(), &RouteWire::id);
            built->finishes[body].colour = wire->colour;
            state.bodies.push_back({body, f.id, std::move(solid)});
        }
    }
    f.routed = std::move(built);
}

namespace {
void changeCuts(Document& document, const std::function<void(PartModel&)>& change) {
    document.transact(QObject::tr("Wire cut lengths"), [&](PartModel& m) {
        change(m);
        return true;
    }, [&](const PartModel& m) {
        for (const auto& f : m.features) {
            if (f.route && !f.routed && document.model().feature(f.id)->routed)
                throw std::invalid_argument(f.message.toStdString());
        }
        return true;
    });
    if (!document.editError().isEmpty()) throw std::invalid_argument(document.editError().toStdString());
}
} // namespace

void setRouteCuts(Document& document, const RouteDefaults& defaults, const std::vector<WireCutEdit>& wires) {
    route::Cut{}.apply(defaults.snapshot);
    route::Cut{}.apply(defaults.harness);
    for (const auto& edit : wires) route::Cut{}.apply(edit.options);
    changeCuts(document, [&](PartModel& m) {
        if (!(m.routeDefaults ? *m.routeDefaults == defaults : defaults == RouteDefaults{}))
            m.routeDefaults = std::make_shared<RouteDefaults>(defaults);
        for (const auto& edit : wires) {
            auto* f = m.feature(edit.feature);
            if (!f || !f->route) throw std::invalid_argument("Choose a route.");
            auto g = std::make_shared<RouteGraph>(*f->route);
            const auto w = std::ranges::find(g->wires, edit.wire, &RouteWire::id);
            if (w == g->wires.end()) throw std::invalid_argument("Choose a wire on this route.");
            if (w->cut == edit.options) continue;
            w->cut = edit.options;
            f->route = std::move(g);
        }
    });
}

void setWireCut(Document& document, QUuid feature, QUuid wire, const route::CutOptions& options) {
    const auto d = document.model().routeDefaults;
    setRouteCuts(document, d ? *d : RouteDefaults{}, {{feature, wire, options}});
}

} // namespace bl::doc
