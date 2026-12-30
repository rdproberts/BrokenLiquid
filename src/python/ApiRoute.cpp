#include "python/ApiContext.h"
#include "python/ApiCuts.h"

#include "assembly/Context.h"
#include "doc/RouteBranches.h"
#include "electrical/WireTypes.h"
#include "route/Path.h"

#include <QSet>

#include <algorithm>

namespace bl::python {
namespace {

using namespace py::literals;
using doc::RouteNode;
using Link = doc::ExternalReference;

doc::RouteWire snapshot(const QString& name, std::optional<electrical::WireColour> colour = {}) {
    const auto& table = electrical::standardWires();
    const electrical::SheetData* sheet = nullptr;
    if (auto* w = table.wire(name)) {
        sheet = w;
        if (!colour) colour = w->colour;
    } else if (auto* c = table.cable(name)) {
        sheet = c;
        if (!colour) colour = c->jacket;
    }
    if (!sheet || !sheet->diameter) fail(QStringLiteral("Choose a wire or cable with an outside diameter instead of %1.").arg(name));
    doc::RouteWire wire;
    wire.name = sheet->name;
    wire.source = sheet->source;
    wire.diameter = *sheet->diameter;
    if (sheet->fixedBend) wire.fixedBend = sheet->fixedBend->mm(wire.diameter);
    if (sheet->movingBend) wire.movingBend = sheet->movingBend->mm(wire.diameter);
    if (colour) {
        wire.colour = QColor::fromRgb(electrical::rgbOf(colour->main));
        if (colour->second) wire.stripe = QColor::fromRgb(electrical::rgbOf(*colour->second));
    }
    return wire;
}

struct Run {
    const doc::PartModel& model;
    const doc::RouteGraph* old;
    doc::RouteGraph graph;
    std::vector<Link> links;
    const assembly::AssemblyModel* context = nullptr;
    const assembly::Component* owner = nullptr;
    QSet<QUuid> taken;

    const doc::PartModel& source(const PyAssembly& assembly, QUuid component, const std::vector<Link::Step>& inside) {
        auto& a = assembly.assembly();
        if (context && context != &a.model()) throw Error("Choose connections in one assembly.");
        if (!context) {
            context = &a.model();
            for (const auto& c : context->components) {
                if (c.fileId != model.fileId || c.suppressed || c.isCopy()) continue;
                if (owner) throw Error("Use a harness part placed just once in the assembly.");
                owner = &c;
            }
            if (!owner) throw Error("Insert the harness part in the assembly before routing.");
        }
        auto* c = context->component(component);
        for (const auto& step : inside) {
            c = c && !c->suppressed && c->assembly ? c->assembly->component(step.component) : nullptr;
            if (!c || c->fileId != step.file) throw Error("Choose an existing component inside the assembly.");
        }
        if (!c || !c->part || c->assembly) throw Error("Choose a part component with a connection point.");
        return *c->part;
    }

    void guide(py::handle value, bool end) {
        auto& node = graph.nodes.emplace_back();
        const doc::PartModel* doc = &model;
        Link* link = nullptr;
        if (py::isinstance<py::sequence>(value) && !py::isinstance<py::str>(value)) {
            auto args = py::reinterpret_borrow<py::sequence>(value);
            if (args.size() < 2 || args.size() > 3) throw Error("Give a connection and pin or a point (x, y, z).");
            std::vector<Link::Step> inside;
            if (auto component = routeComponent(args[0], inside)) {
                doc = &source(component->first, component->second, inside);
                link = &links.emplace_back();
                link->inside = std::move(inside);
                link->kind = Link::Kind::Route;
                link->source = component->second;
                if (args.size() == 3) node.pin = q(py::str(args[2]).cast<std::string>());
                value = args[1];
            } else if (args.size() == 2) {
                node.pin = q(py::str(args[1]).cast<std::string>());
                value = args[0];
            } else {
                node.at = pointOf(value);
                value = {};
            }
        }
        if (value) {
            const doc::Feature* feature = nullptr;
            if (py::isinstance<PyFeature>(value)) {
                auto f = value.cast<PyFeature>();
                if (f.part.part().model().fileId == doc->fileId) feature = doc->feature(f.id);
            } else if (py::isinstance<py::str>(value)) {
                const auto name = q(py::cast<std::string>(value));
                for (const auto& f : doc->features) {
                    if (f.name == name) feature = &f;
                }
            }
            if (!feature) throw Error("Choose a connection point, a clip or a point (x, y, z).");
            node.connection = feature->id;
            const auto c = std::ranges::find(doc->connections, feature->id, &doc::BuiltConnection::id);
            if (c == doc->connections.end()) throw Error("Choose a built connection point or clip.");
            node.kind = end ? RouteNode::Kind::Pin : RouteNode::Kind::Clip;
            if (end && node.pin.isEmpty() && c->pins.size() == 1) node.pin = c->pins.front().number;
            if (!end && !node.pin.isEmpty()) throw Error("A clip has no pin number.");
            if (auto why = doc::locateRouteNode(node, doc->connections); !why.isEmpty()) fail(why);
            if (link) {
                link->datum.feature = node.connection;
                node.link = link->id;
            }
        }
        if (old) {
            for (const auto& n : old->nodes) {
                if (taken.contains(n.id) || n.kind != node.kind || n.connection != node.connection ||
                    n.pin != node.pin || n.link.isNull() != node.link.isNull()) continue;
                if (link) {
                    const auto it = std::ranges::find(model.external, n.link, &Link::id);
                    if (it == model.external.end() || it->source != link->source || it->inside != link->inside) continue;
                    node.link = link->id = n.link;
                } else if (node.connection.isNull() && !node.at.IsEqual(n.at, 1e-9)) continue;
                node.id = n.id;
                taken.insert(n.id);
                break;
            }
        }
    }

    void order(doc::RouteSegment& segment) {
        for (size_t i = 0; i < graph.nodes.size(); ++i) {
            auto& n = graph.nodes[i];
            // A moved free point has no connection to identify it. Match unchanged points first.
            if (old && n.kind == RouteNode::Kind::Free && !taken.contains(n.id) && i < old->nodes.size()) {
                const auto& previous = old->nodes[i];
                if (previous.kind == n.kind && !taken.contains(previous.id)) n.id = previous.id;
            }
            segment.nodes.push_back(n.id);
        }
    }
};

PyFeature makeRoute(const PyPart& part, py::object from, py::object to, py::object wire, py::iterable through,
                    bool smooth, py::object radius, bool individual, std::string colour,
                    std::optional<PyFeature> replace, std::string name) {
    auto& document = part.part();
    doc::Feature f;
    f.type = doc::FeatureType::Route;
    if (replace) {
        if (!(replace->part == part) || !replace->get().route || replace->get().route->segments.size() != 1) {
            throw Error("Choose a single route in this part to replace.");
        }
        f = replace->get();
    }
    Run run{document.model(), f.route.get()};
    auto& segment = run.graph.segments.emplace_back();
    if (run.old) segment.id = run.old->segments.front().id;
    f.body = segment.id;
    run.graph.individual = individual;
    segment.smooth = smooth;
    segment.radius = lengthOf(radius, part.get().units());
    if (segment.radius < 0) throw Error("Give a non-negative bend radius.");
    std::optional<electrical::WireColour> finish;
    if (!colour.empty()) {
        finish = electrical::wireColour(q(colour));
        if (!finish) throw Error("Give a wire colour such as RD or GNYE.");
    }
    auto add = [&](const py::handle& entry) {
        if (!py::isinstance<py::str>(entry)) throw Error("Give a wire or cable name.");
        auto w = snapshot(q(entry.cast<std::string>()), finish);
        if (run.old) {
            for (const auto& prev : run.old->wires) {
                if (prev.name == w.name && !run.taken.contains(prev.id)) {
                    w.id = prev.id;
                    w.cut = prev.cut;
                    run.taken.insert(w.id);
                    break;
                }
            }
        }
        segment.wires.push_back(w.id);
        run.graph.wires.push_back(w);
    };
    if (py::isinstance<py::str>(wire)) add(wire);
    else if (py::isinstance<py::sequence>(wire)) {
        for (auto entry : wire) add(entry);
    } else throw Error("Give a wire name or a list of names.");
    run.guide(from, true);
    for (auto guide : through) run.guide(guide, false);
    run.guide(to, true);
    run.order(segment);
    f.route = std::make_shared<const doc::RouteGraph>(std::move(run.graph));
    if (!name.empty()) f.name = q(name);
    const auto changed = document.transact(QStringLiteral("Route"), [&](doc::PartModel& m) {
        if (replace) {
            *m.feature(f.id) = f;
            std::erase_if(m.external, [&](const Link& link) { return link.feature == f.id && link.kind == Link::Kind::Route; });
        } else {
            ++m.routeCount;
            if (f.name.isEmpty()) f.name = QStringLiteral("Route%1").arg(m.routeCount);
            if (m.rollback >= 0 && m.rollback <= int(m.features.size())) m.features.insert(m.features.begin() + m.rollback++, f);
            else m.features.push_back(f);
        }
        for (auto& link : run.links) {
            link.feature = f.id;
            if (auto why = assembly::addReference(*run.context, *run.owner, m, link); !why.isEmpty()) fail(why);
        }
        return true;
    }, [&](const doc::PartModel& m) {
        auto* built = m.feature(f.id);
        if (!built || !built->routed) fail(built && !built->message.isEmpty() ? built->message : QStringLiteral("The route did not build."));
        if (built->state == doc::FeatureState::Warning &&
            PyErr_WarnEx(PyExc_UserWarning, u8(built->message).c_str(), 2) < 0) throw py::error_already_set();
        return true;
    });
    if (!changed && !document.editError().isEmpty()) fail(document.editError());
    return {part, f.id};
}

const doc::Feature& routeOf(const PyFeature& f) {
    const auto& feature = f.get();
    if (!feature.routed || !feature.route) throw Error("Choose a built Route feature.");
    return feature;
}

template<class T>
QUuid idAt(const std::vector<T>& items, int i) {
    if (i < 0 || size_t(i) >= items.size()) throw Error("Choose an existing route index.");
    return items[i].id;
}

template<class T>
py::list indices(const std::vector<T>& items, const std::vector<QUuid>& ids) {
    py::list result;
    for (auto id : ids) result.append(std::ranges::find(items, id, &T::id) - items.begin());
    return result;
}

void change(const PyFeature& f, const std::function<void(Run&, const doc::BuiltRoute&)>& edit) {
    auto& document = f.part.part();
    const auto& feature = routeOf(f);
    Run run{document.model(), nullptr};
    run.graph = *feature.route;
    try {
        edit(run, *feature.routed);
        doc::editRoute(document, f.id, std::move(run.graph), [&](doc::PartModel& m) {
            for (auto& link : run.links) {
                link.feature = f.id;
                if (auto why = assembly::addReference(*run.context, *run.owner, m, link); !why.isEmpty()) fail(why);
            }
        });
    } catch (const std::invalid_argument& e) {
        throw Error(e.what());
    }
}

RouteNode newGuide(Run& run, py::handle value, bool end) {
    run.guide(value, end);
    auto node = run.graph.nodes.back();
    run.graph.nodes.pop_back();
    return node;
}

} // namespace

void defineRoutes(py::class_<PyPart, PyDocument>& cls, py::class_<PyFeature>& features) {
    features.def_property_readonly("route_segments", [](const PyFeature& f) {
        const auto& r = routeOf(f);
        py::list result;
        for (const auto& s : r.route->segments)
            result.append(py::dict("id"_a = u8(s.id.toString()), "nodes"_a = indices(r.route->nodes, s.nodes),
                                   "wires"_a = indices(r.route->wires, s.wires),
                                   "diameter"_a = r.routed->diameters.value(s.id),
                                   "length"_a = r.routed->paths.value(s.id)->length));
        return result;
    }, "Segments with persistent IDs, zero-based node and wire indices, diameter and centreline length in mm.")
    .def_property_readonly("route_nodes", [](const PyFeature& f) {
        const auto& r = routeOf(f);
        py::list result;
        const char* kinds[] = {"free", "pin", "clip", "junction", "splice"};
        for (const auto& saved : r.route->nodes) {
            const auto n = r.routed->nodes.value(saved.id);
            result.append(py::dict("id"_a = u8(n.id.toString()), "kind"_a = kinds[int(n.kind)],
                                   "point"_a = py::make_tuple(n.at.X(), n.at.Y(), n.at.Z()),
                                   "pin"_a = u8(n.pin), "splice"_a = u8(n.spliceKind), "length"_a = n.spliceLength));
        }
        return result;
    }, "Guides in index order, with persistent IDs, positions in mm and splice details.")
    .def_property_readonly("wire_paths", [](const PyFeature& f) {
        const auto& r = routeOf(f);
        py::list result;
        for (const auto& w : r.route->wires) {
            const auto path = r.routed->ways.value(w.id);
            result.append(py::dict("id"_a = u8(w.id.toString()), "name"_a = u8(w.name),
                                   "segments"_a = indices(r.route->segments, path.segments),
                                   "nodes"_a = indices(r.route->nodes, path.ends), "length"_a = path.length,
                                   "offset_error"_a = path.offsetError));
        }
        return result;
    }, "Each wire's ordered path, centreline length and estimated maximum error in mm for a fixed offset "
       "within each bundle. Excludes twisting, slack and changes of place.")
    .def("route_branch", [](const PyFeature& f, int segment, double fraction, int wire, py::object to) {
        change(f, [&](Run& run, const auto& built) {
            auto& g = run.graph;
            doc::pullBranch(g, built, idAt(g.segments, segment), fraction, newGuide(run, to, true), idAt(g.wires, wire));
        });
    }, "segment"_a, "fraction"_a, "wire"_a, "to"_a,
       "Divert a bundled wire to a new pin or point from a fraction of the segment. Indices start at zero.")
    .def("route_junction", [](const PyFeature& f, int segment, double fraction) {
        change(f, [&](Run& run, const auto& built) {
            doc::divideRoute(run.graph, built, idAt(run.graph.segments, segment), fraction);
        });
    }, "segment"_a, "fraction"_a, "Split a segment at a fraction of its length, keeping the wires continuous.")
    .def("route_splice", [](const PyFeature& f, int segment, double fraction, std::string kind, double length) {
        if (q(kind).trimmed().isEmpty()) throw Error("Give the splice a kind.");
        change(f, [&](Run& run, const auto& built) {
            doc::divideRoute(run.graph, built, idAt(run.graph.segments, segment), fraction, q(kind), length);
        });
    }, "segment"_a, "fraction"_a, "kind"_a, "length"_a, "End the wires and start new ones across a splice of length in mm.")
    .def("remove_splice", [](const PyFeature& f, int node) {
        change(f, [&](Run& run, const auto&) { doc::removeSplice(run.graph, idAt(run.graph.nodes, node)); });
    }, "node"_a, "Remove a splice and restore the through wires.")
    .def("slide_junction", [](const PyFeature& f, int node, int segment, double fraction) {
        change(f, [&](Run& run, const auto& built) {
            doc::slideJunction(run.graph, built, idAt(run.graph.nodes, node), idAt(run.graph.segments, segment), fraction);
        });
    }, "node"_a, "segment"_a, "fraction"_a, "Move a junction a fraction of the way along an adjoining segment.")
    .def("separate_run", [](const PyFeature& f, int segment, int wire, py::object via) {
        change(f, [&](Run& run, const auto&) {
            auto& g = run.graph;
            doc::separateRun(g, idAt(g.segments, segment), idAt(g.wires, wire), newGuide(run, via, false));
        });
    }, "segment"_a, "wire"_a, "via"_a, "Take a wire out of a shared run via a point or clip.")
    .def("join_runs", [](const PyFeature& f, int keep, int remove) {
        change(f, [&](Run& run, const auto&) {
            doc::joinRuns(run.graph, idAt(run.graph.segments, keep), idAt(run.graph.segments, remove));
        });
    }, "keep"_a, "remove"_a, "Combine runs with the same ends, retaining the first path.")
    .def("add_route_wire", [](const PyFeature& f, std::string name, int start, py::object end, std::vector<int> via) {
        change(f, [&](Run& run, const auto&) {
            auto& g = run.graph;
            const auto from = idAt(g.nodes, start);
            std::vector<QUuid> path;
            for (int i : via) path.push_back(idAt(g.segments, i));
            if (!py::isinstance<py::int_>(end)) {
                run.guide(end, true);
                doc::addRouteWire(g, snapshot(q(name)), from, g.nodes.back().id, path);
            } else doc::addRouteWire(g, snapshot(q(name)), from, idAt(g.nodes, end.cast<int>()), path);
        });
    }, "name"_a, "start"_a, "end"_a, "via"_a = std::vector<int>{},
       "Add a library wire between node indices along existing segments, optionally choosing the segment "
       "indices in order. A new point or pin as end creates a branch.")
    .def("change_route_wire", [](const PyFeature& f, int wire, std::string name) {
        change(f, [&](Run& run, const auto&) {
            auto w = snapshot(q(name));
            w.id = idAt(run.graph.wires, wire);
            run.graph.wires[wire] = w;
        });
    }, "wire"_a, "name"_a, "Change a wire from the library, keeping its identity and path.");
    cls.def("route", &makeRoute, "from_"_a, "to"_a, "wire"_a, "through"_a = py::tuple(), "smooth"_a = true,
            "bend_radius"_a = 0.0, py::kw_only(), "individual"_a = false, "colour"_a = "", "replace"_a = py::none(),
            "name"_a = "",
            "Sweep a wire or cable between connection points. Give a feature or name, (feature, pin number), "
            "or (component, name, pin number) for another part in the assembly. Through points are clips "
            "or (component, clip name). Free (x, y, z) points work anywhere. Give a library name such as "
            "'UL 1007 24 AWG' or a list for a bundle. individual=True draws separate wires. colour can be "
            "RD or GNYE, for example. smooth=False rounds straight runs. bend_radius in mm can increase "
            "the fixed bend from the data sheet. Tight bends give a warning. Pass replace=feature to edit.");
    cls.def("set_cut_defaults", [](const PyPart& p, const py::kwargs& args) {
        auto d = defaultsOf(p);
        d.harness = cutOptions(d.harness, args, p.get().units());
        useCuts(p, d);
    }, "Set harness overrides for start, end, slack percent, step or moving. None restores inheritance.");
    features.def("set_cut", [](const PyFeature& f, int wire, const py::kwargs& args) {
        auto graph = f.get().route;
        if (!graph || wire < 0 || size_t(wire) >= graph->wires.size()) throw Error("Choose a wire index on this route.");
        const auto& w = graph->wires[wire];
        try {
            doc::setWireCut(f.part.part(), f.id, w.id, cutOptions(w.cut, args, f.part.get().units()));
        } catch (const std::invalid_argument& e) {
            throw Error(e.what());
        }
    }, "wire"_a = 0, "Set start and end allowances, slack percent, step and moving on one wire (zero-based). "
       "None clears an override. Add both ends, then slack, then round up.")
    .def_property_readonly("cuts", [](const PyFeature& f) {
        py::list result;
        if (auto built = f.get().routed) {
            for (const auto& w : f.get().route->wires) {
                auto c = built->cuts.value(w.id);
                result.append(py::dict("name"_a = u8(w.name), "length"_a = c.length, "start"_a = c.settings.start,
                                       "end"_a = c.settings.end, "slack"_a = c.settings.slack, "step"_a = c.settings.step,
                                       "moving"_a = c.settings.moving, "required"_a = c.required, "cut_length"_a = c.cutLength,
                                       "tightest"_a = std::isfinite(c.tightest) ? py::cast(c.tightest) : py::none(),
                                       "tight"_a = c.tight));
            }
        }
        return result;
    }, "Per-wire lengths, effective allowances, slack, rounding and bend checks in mm. Zero required means unknown; tight says whether a bend is under it or under the bend radius of the run.")
    .def_property_readonly("length", [](const PyFeature& f) -> std::optional<double> {
        if (!f.get().routed) return {};
        double total = 0;
        for (const auto& cut : f.get().routed->cuts) total += cut.length;
        return total;
    }, "Total wire length along the curves in mm, counting every wire in a bundle.")
    .def_property_readonly("cut_length", [](const PyFeature& f) -> std::optional<double> {
        if (!f.get().routed) return {};
        double total = 0;
        for (const auto& cut : f.get().routed->cuts) total += cut.cutLength;
        return total;
    }, "Sum of individually rounded cut lengths in mm.")
    .def_property_readonly("tightest", [](const PyFeature& f) -> std::optional<double> {
        if (!f.get().routed) return {};
        double r = std::numeric_limits<double>::infinity();
        for (const auto& cut : f.get().routed->cuts) r = std::min(r, cut.tightest);
        if (!std::isfinite(r)) return {};
        return r;
    }, "Smallest bend radius in mm, or None for a straight run or missing route.")
    .def_property_readonly("route_length", [](const PyFeature& f) -> std::optional<double> {
        if (!f.get().routed) return {};
        double total = 0;
        for (const auto& path : f.get().routed->paths) total += path->length;
        return total;
    }, "Total centreline length in mm, or None without a built route.")
    .def_property_readonly("route_wires", [](const PyFeature& f) {
        std::vector<std::string> names;
        if (auto graph = f.get().route) {
            for (const auto& wire : graph->wires) names.push_back(u8(wire.name));
        }
        return names;
    }, "Wire and cable names saved with the route.")
    .def_property_readonly("route_stale", [](const PyFeature& f) {
        if (auto graph = f.get().route) {
            for (const auto& w : graph->wires) {
                try {
                    auto current = snapshot(w.name);
                    if (w.diameter != current.diameter || w.fixedBend != current.fixedBend ||
                        w.movingBend != current.movingBend || w.source != current.source) return true;
                } catch (const Error&) {
                    return true;
                }
            }
        }
        return false;
    }, "True if a saved wire size, fixed bend or source differs from the library.");
}

} // namespace bl::python
