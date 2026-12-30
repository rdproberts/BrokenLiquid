#include "python/ApiContext.h"

#include "assembly/Context.h"
#include "doc/Route.h"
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

} // namespace

void defineRoutes(py::class_<PyPart, PyDocument>& cls, py::class_<PyFeature>& features) {
    cls.def("route", &makeRoute, "from_"_a, "to"_a, "wire"_a, "through"_a = py::tuple(), "smooth"_a = true,
            "bend_radius"_a = 0.0, py::kw_only(), "individual"_a = false, "colour"_a = "", "replace"_a = py::none(),
            "name"_a = "",
            "Sweep a wire or cable between connection points. Give a feature or name, (feature, pin number), "
            "or (component, name, pin number) for another part in the assembly. Through points are clips "
            "or (component, clip name). Free (x, y, z) points work anywhere. Give a library name such as "
            "'UL 1007 24 AWG' or a list for a bundle. individual=True draws separate wires. colour can be "
            "RD or GNYE, for example. smooth=False rounds straight runs. bend_radius in mm can increase "
            "the fixed bend from the data sheet. Tight bends give a warning. Pass replace=feature to edit.");
    features.def_property_readonly("route_length", [](const PyFeature& f) -> std::optional<double> {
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
                    if (w.diameter != current.diameter || w.fixedBend != current.fixedBend || w.source != current.source) return true;
                } catch (const Error&) {
                    return true;
                }
            }
        }
        return false;
    }, "True if a saved wire size, fixed bend or source differs from the library.");
}

} // namespace bl::python
