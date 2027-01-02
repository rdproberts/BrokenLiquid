#include "electrical/Harness.h"

#include "assembly/AssemblyDocument.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "doc/RouteBranches.h"
#include "doc/RoutePlan.h"

#include <QFileInfo>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Face.hxx>
#include <algorithm>
#include <stdexcept>

namespace bl::electrical {
namespace {
using namespace Qt::StringLiterals;
using assembly::AssemblyDocument;
using assembly::AssemblyModel;
using assembly::Component;
using doc::HarnessEnd;
using doc::HarnessSnapshot;
using doc::RouteGraph;
using doc::RouteNode;
using doc::RouteSegment;
using doc::RouteWire;
using Link = doc::ExternalReference;

[[noreturn]] void refuse(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

void checkAssembly(const Project& p, const AssemblyModel& m) {
    if (p.assembly.id != m.fileId)
        refuse(QObject::tr("Link this wiring project to the assembly first."));
}

const Harness* named(const Project& p, QUuid id) {
    for (const auto& h : p.harnesses)
        if (h.id == id)
            return &h;
    return nullptr;
}

QString stock(const Component& c) {
    if (!c.part->electrical.number.isEmpty()) return c.part->electrical.number;
    for (const auto& prop : c.part->properties)
        if (prop.name.toLower().remove(' ') == "partnumber")
            return prop.value;
    return QFileInfo(c.file).completeBaseName();
}

struct Terminals {
    QHash<QUuid, HarnessEnd> ends;
    QHash<QUuid, RoutePick> picks;
};

Terminals terminals(const Project& p, const AssemblyModel& m) {
    Terminals result;
    const auto choices = connectors(m);
    const auto targets = routeTargets(nullptr, &m);
    QMap<QList<QUuid>, QList<const RoutePick*>> byComponent;
    for (const auto& pick : targets) {
        if (!pick.source || pick.node.kind != RouteNode::Kind::Pin)
            continue;
        QList<QUuid> path{pick.source->source};
        for (const auto& step : pick.source->inside)
            path << step.component;
        byComponent[path].append(&pick);
    }
    for (const auto& device : p.devices) {
        const auto& path = device.component;
        if (path.isEmpty())
            continue;
        QString part = device.partNumber, maker;
        for (const auto& c : choices) {
            if (c.path != path) continue;
            if (part.isEmpty()) part = c.partNumber;
            if (part == c.partNumber) maker = c.maker;
            break;
        }
        const auto options = byComponent.value(path);
        for (const auto& pin : device.pins) {
            result.ends[pin.id] = {device.id, pin.id, device.tag, part, pin.number, path, maker};
            // A pin of a board is "J1.3": pin 3 of its connector J1. Its signal is no name to find it by.
            const bool onBoard = !pin.source.isEmpty();
            for (const auto& name : {pin.number, onBoard ? QString() : pin.name}) {
                if (name.isEmpty())
                    continue;
                const RoutePick* match = nullptr;
                int found = 0;
                for (const auto* op : options) {
                    if (onBoard ? op->group + QLatin1Char('.') + op->node.pin == name
                                : (name == pin.number ? op->node.pin : op->node.pinName) == name) {
                        match = op;
                        ++found;
                    }
                }
                if (found == 1) {
                    result.picks.insert(pin.id, *match);
                    break;
                }
            }
        }
    }
    return result;
}

RouteWire material(const Project& p, const Wire& wire, double fallback) {
    SheetData data;
    auto colour = wire.colour;
    const auto* type = p.types.wire(wire.type);
    if (!type)
        type = standardWires().wire(wire.type);
    if (type) {
        data = *type;
        if (!colour)
            colour = type->colour;
    } else
        data.name = wire.size ? textOf(*wire.size) : wire.type;
    if (data.name.isEmpty())
        data.name = QObject::tr("Unspecified wire");
    if (!data.diameter && fallback > 0 && std::isfinite(fallback))
        data.diameter = fallback;
    if (!data.diameter)
        refuse(QObject::tr("Wire %1 needs an outside diameter. Choose a type or give a diameter.")
                   .arg(wire.number));
    auto result = routeWire(data, colour);
    result.id = wire.id;
    return result;
}

QHash<QUuid, const Cable*> cablesOf(const Project& p) {
    QHash<QUuid, const Cable*> of;
    for (const auto& c : p.cables)
        for (const auto& wire : c.cores)
            of.insert(wire, &c);
    return of;
}

struct Known { // a project by its ids
    explicit Known(const Project& p) : cables(cablesOf(p)) {
        for (const auto& wire : p.wires)
            wires.insert(wire.id, &wire);
        for (const auto& d : p.devices)
            for (const auto& pin : d.pins)
                pins.insert(pin.id, {&d, &pin});
    }
    QHash<QUuid, const Wire*> wires;
    QHash<QUuid, std::pair<const Device*, const DevicePin*>> pins;
    QHash<QUuid, const Cable*> cables;
};

bool changed(const Project& p, const Known& known, const RouteGraph& graph) {
    const auto& copy = *graph.snapshot;
    const auto* h = named(p, copy.harness);
    if (!h || copy.project != p.id || h->name != copy.name || h->wires.size() != copy.rows.size() ||
        graph.wires.size() != size_t(h->wires.size()))
        return true;
    const QSet<QUuid> members(h->wires.begin(), h->wires.end());
    const auto differs = [&](const HarnessEnd& end) {
        const auto [d, pin] = known.pins.value(end.pin);
        return !d || d->id != end.device || d->tag != end.tag || d->component != end.component || pin->number != end.number ||
               (!d->partNumber.isEmpty() && d->partNumber != end.partNumber);
    };
    for (const auto& w : graph.wires) {
        const auto* wire = known.wires.value(w.id);
        const auto row = copy.rows.value(w.id);
        if (!wire || !members.contains(w.id) || row.number != wire->number || row.from.pin != wire->from ||
            row.to.pin != wire->to || differs(row.from) || differs(row.to))
            return true;
        const auto* c = known.cables.value(w.id);
        if (row.cable != (c ? c->tag : QString{}) || row.cableType != (c ? c->type : QString{}))
            return true;
        try {
            const auto live = material(p, *wire, copy.fallbackDiameter);
            if (live.name != w.name || live.diameter != w.diameter || live.colourCode != w.colourCode ||
                live.fixedBend != w.fixedBend || live.movingBend != w.movingBend)
                return true;
        } catch (const std::exception&) {
            return true;
        }
    }
    return false;
}

// Runs with the same two terminals share a bundle. Refreshing a run keeps
// its id, its guides and the wire's local cut settings.
void populate(const Project& p, const Harness& h, const AssemblyModel& m, const Component& owner,
              doc::PartModel& part, double fallback) {
    const auto terminalsHere = terminals(p, m);
    auto snap = std::make_shared<HarnessSnapshot>();
    snap->project = p.id;
    snap->harness = h.id;
    snap->name = h.name;
    snap->fallbackDiameter = fallback;
    auto graph = std::make_shared<RouteGraph>();
    graph->snapshot = snap;
    const auto* existing = harnessFeature(part);
    const auto old = existing ? existing->route : nullptr;
    if (old && old->snapshot->harness != h.id)
        refuse(QObject::tr("Open the part for this harness."));
    if (old)
        graph->individual = old->individual;
    auto& feature = existing ? *part.feature(existing->id) : part.features.emplace_back();
    if (!existing) {
        feature.type = doc::FeatureType::Route;
        feature.name = QStringLiteral("Route%1").arg(++part.routeCount);
    }
    const auto fid = feature.id;
    QMap<std::pair<QUuid, QUuid>, int> run;
    std::vector<Link> links;
    QSet<QUuid> active;
    const auto attach = [&](QUuid pin, QUuid previous) {
        auto pick = terminalsHere.picks.value(pin);
        if (!pick.source)
            refuse(QObject::tr("Match each device to a component and check its pin numbers and names."));
        if (!previous.isNull())
            pick.node.id = previous;
        pick.source->id = pick.node.link = QUuid::createUuid();
        pick.source->feature = fid;
        links.push_back(*pick.source);
        graph->nodes.push_back(pick.node);
        return pick.node.id;
    };
    const auto cables = cablesOf(p);
    QHash<QUuid, const Wire*> all;
    for (const auto& w : p.wires)
        all.insert(w.id, &w);
    // A stock or colour change leaves the routing graph intact, including
    // hand-drawn branches, individual guides and links through clips.
    const bool sameRuns =
        old && old->wires.size() == size_t(h.wires.size()) && std::ranges::all_of(h.wires, [&](auto id) {
            const auto& w = *all.value(id);
            const auto row = old->snapshot->rows.value(id);
            return row.from == terminalsHere.ends.value(w.from) && row.to == terminalsHere.ends.value(w.to) &&
                   std::ranges::any_of(old->wires, [&](const auto& wire) { return wire.id == id; });
        });
    // Runs along prepared paths stay too when wires come, go or change their pins. Those start again from pin to pin.
    QSet<QUuid> kept;
    if (sameRuns || (old && old->prepared)) {
        graph->nodes = old->nodes;
        graph->segments = old->segments;
        graph->prepared = old->prepared;
        std::vector<QUuid> gone;
        for (const auto& wire : old->wires) {
            const auto it = all.constFind(wire.id);
            const auto row = old->snapshot->rows.value(wire.id);
            const bool stays = sameRuns || (it != all.cend() && h.wires.contains(wire.id) &&
                                            row.from == terminalsHere.ends.value((*it)->from) &&
                                            row.to == terminalsHere.ends.value((*it)->to));
            if (stays) kept.insert(wire.id);
            else gone.push_back(wire.id);
        }
        doc::dropRouteWires(*graph, gone);
        doc::forgetWires(*graph, QSet<QUuid>(gone.begin(), gone.end()));
    }
    for (auto id : h.wires) {
        const auto& w = *all.value(id);
        if (!terminalsHere.picks.contains(w.from) || !terminalsHere.picks.contains(w.to))
            refuse(QObject::tr("Check both pins of wire %1 and link their devices to components.")
                       .arg(w.number));
        auto& row = snap->rows[id];
        row.number = w.number;
        row.from = terminalsHere.ends.value(w.from);
        row.to = terminalsHere.ends.value(w.to);
        if (const auto* c = cables.value(id)) {
            row.cable = c->tag;
            row.cableType = c->type;
        }
        auto wire = material(p, w, fallback);
        if (old)
            for (const auto& ow : old->wires)
                if (ow.id == id)
                    wire.cut = ow.cut;
        graph->wires.push_back(wire);
        if (kept.contains(id))
            continue;
        const std::pair<QUuid, QUuid> key = std::minmax(w.from, w.to);
        if (run.contains(key)) {
            graph->segments[run.value(key)].wires.push_back(id);
            continue;
        }
        run.insert(key, int(graph->segments.size()));
        auto& segment = graph->segments.emplace_back();
        const RouteSegment* saved = nullptr;
        if (old && !old->prepared)
            for (const auto& s : old->segments) {
                if (std::ranges::find(s.wires, id) == s.wires.end() || active.contains(s.id))
                    continue;
                if (saved)
                    refuse(QObject::tr(
                        "Edit branched runs in Branches and Splices before changing their ends."));
                saved = &s;
            }
        if (saved) {
            segment = *saved;
            active.insert(segment.id);
            segment.nodes.clear();
        }
        segment.wires = {id};
        segment.nodes.push_back(attach(w.from, saved ? saved->nodes.front() : QUuid{}));
        if (saved)
            for (size_t i = 1; i + 1 < saved->nodes.size(); ++i) {
                const auto node = saved->nodes[i];
                segment.nodes.push_back(node);
                const auto guide = std::ranges::find(old->nodes, node, &RouteNode::id);
                if (guide == old->nodes.end())
                    refuse(QObject::tr("Check the missing guide before updating."));
                graph->nodes.push_back(*guide);
            }
        segment.nodes.push_back(attach(w.to, saved ? saved->nodes.back() : QUuid{}));
    }
    if (graph->wires.empty())
        refuse(QObject::tr("Choose at least one wire with two pins."));
    feature.body = graph->segments.front().id;
    feature.route = graph;
    auto defaults = std::make_shared<doc::RouteDefaults>();
    if (part.routeDefaults)
        defaults->harness = part.routeDefaults->harness;
    defaults->project = p.id;
    defaults->snapshot = p.cuts;
    part.routeDefaults = defaults;
    std::erase_if(part.external, [&](const Link& l) {
        return l.feature == fid && l.kind == Link::Kind::Route &&
               std::ranges::none_of(graph->nodes, [&](const auto& n) { return n.link == l.id; });
    });
    for (auto& link : links)
        if (auto why = assembly::addReference(m, owner, part, link); !why.isEmpty())
            refuse(why);
}

// Follow only the matching creation at the top of the other history.
// In particular never roll back a later assembly edit to reach it.
void pairCreation(WiringDocument& d, AssemblyDocument& a, QUuid file, QUuid component, const QString& label) {
    auto inProject = [&d, file] {
        return std::ranges::any_of(d.project().harnesses, [&](const auto& h) { return h.part.id == file; });
    };
    auto inAssembly = [&a, component] { return a.model().component(component) != nullptr; };
    const auto watch = [&](doc::DocumentBase& from, doc::DocumentBase& to, auto present, auto other) {
        QObject::connect(&from, &doc::DocumentBase::historyChanged, &to,
                         [&from, &to, label, present, other, was = true]() mutable {
                             const bool here = present();
                             if (std::exchange(was, here) == here || other() == here)
                                 return;
                             if (here && from.undoLabel() == label && to.redoLabel() == label)
                                 to.redo();
                             if (!here && from.redoLabel() == label && to.undoLabel() == label)
                                 to.undo();
                         });
    };
    watch(d, a, inProject, inAssembly);
    watch(a, d, inAssembly, inProject);
}

void checked(const doc::PartModel& part) {
    const auto* feature = harnessFeature(part);
    if (!feature || !feature->routed || feature->state == doc::FeatureState::Error)
        refuse(feature ? feature->message : QObject::tr("The harness could not be built."));
}

} // namespace

QList<ConnectorChoice> connectors(const AssemblyModel& m) {
    QList<ConnectorChoice> choices;
    const auto visit = [&](auto&& self, const AssemblyModel& model, QString prefix,
                           QList<QUuid> path) -> void {
        for (const auto& c : model.components) {
            if (!c.part || c.suppressed || c.hidden)
                continue;
            const auto name = prefix + c.name;
            auto next = path;
            next.append(c.id);
            if (c.assembly)
                self(self, *c.assembly, name + "/", next);
            else if (std::ranges::any_of(c.part->connections,
                                         [](const auto& conn) { return !conn.pins.empty(); }))
                choices.append({next, name, stock(c), c.part->electrical.maker, c.fileId});
        }
    };
    visit(visit, m, {}, {});
    return choices;
}

QList<QUuid> suggestion(const Device& device, const QList<ConnectorChoice>& choices) {
    int best = 0;
    QList<QUuid> result;
    for (const auto& c : choices) {
        const auto name = c.name.section('/', -1).section('<', 0, 0);
        // A board knows its file. Two of the same are told apart by their names.
        if (!device.board.id.isNull() && c.file != device.board.id)
            continue;
        int score = (device.board.id.isNull() ? 0 : 4) + (name.compare(device.tag, Qt::CaseInsensitive) == 0 ? 2 : 0) +
                    (!device.partNumber.isEmpty() &&
                     c.partNumber.compare(device.partNumber, Qt::CaseInsensitive) == 0);
        if (score > best) {
            best = score;
            result = c.path;
        } else if (score == best)
            result.clear();
    }
    return result;
}

namespace {
void bind(Project& p, Device& device, const QList<QUuid>& path, const AssemblyModel& m) {
    device.component = path;
    // A replacement may renumber contacts. Remember the first matched
    // name for that case, without changing any name given in the table.
    const auto matches = terminals(p, m);
    for (auto& pin : device.pins)
        if (pin.name.isEmpty() && pin.source.isEmpty())
            pin.name = matches.picks.value(pin.id).node.pinName;
}
} // namespace

QStringList bindDevices(WiringDocument& doc, const AssemblyModel& m) {
    checkAssembly(doc.project(), m);
    const auto choices = connectors(m);
    QMap<QList<QUuid>, int> wanted; // two devices never get the same component
    QHash<QUuid, QList<QUuid>> paths;
    QStringList left;
    for (const auto& d : doc.project().devices) {
        const auto path = d.component.isEmpty() ? suggestion(d, choices) : d.component;
        ++wanted[path];
        if (d.component.isEmpty())
            paths.insert(d.id, path);
    }
    for (const auto& d : doc.project().devices)
        if (const auto it = paths.constFind(d.id); it != paths.cend() && (it->isEmpty() || wanted.value(*it) > 1)) {
            left << d.tag;
            paths.erase(it);
        }
    if (!paths.isEmpty())
        doc.transact(QObject::tr("Match devices"), [&](Project& p) {
            for (auto& d : p.devices)
                if (paths.contains(d.id))
                    bind(p, d, paths.value(d.id), m);
            return true;
        });
    return left;
}

void bindDevice(WiringDocument& doc, const QString& tag, const AssemblyModel& m, const QString& component) {
    checkAssembly(doc.project(), m);
    const auto choices = connectors(m);
    doc.transact(QObject::tr("Match device"), [&](Project& p) {
        auto at = std::ranges::find(p.devices, tag, &Device::tag);
        if (at == p.devices.end())
            refuse(QObject::tr("Choose a device from this project."));
        QList<QUuid> path;
        if (component.isEmpty())
            path = suggestion(*at, choices);
        else
            for (const auto& c : choices)
                if (c.name == component)
                    path = c.path;
        if (path.isEmpty())
            refuse(QObject::tr("Choose a component with pins for %1.").arg(tag));
        if (at->component == path)
            return false;
        bind(p, *at, path, m);
        return true;
    });
}

const doc::Feature* harnessFeature(const doc::PartModel& part) {
    for (const auto& f : part.features)
        if (f.route && f.route->snapshot)
            return &f;
    return nullptr;
}

std::vector<bool> harnessesStale(const Project& p, const std::vector<const doc::PartModel*>& parts) {
    const Known known(p);
    std::vector<bool> stale;
    for (const auto* part : parts) {
        const auto* f = harnessFeature(*part);
        stale.push_back(!f || !f->routed || changed(p, known, *f->route) || !part->routeDefaults || part->routeDefaults->snapshot != p.cuts);
    }
    return stale;
}

bool harnessStale(const Project& p, const doc::PartModel& part) { return harnessesStale(p, {&part}).front(); }

QSet<QUuid> wiresAt(const doc::PartModel& part, const TopoDS_Shape& picked) {
    const auto* f = harnessFeature(part);
    if (!f)
        return {};
    QSet<QUuid> all, some;
    for (const auto& w : f->route->wires)
        all.insert(w.id);
    if (picked.IsNull())
        return all;
    const auto key = [](QUuid id) { return id.toString(QUuid::WithoutBraces).toStdString(); };
    for (const auto& body : part.bodies) {
        if (body.feature != f->id)
            continue;
        for (const auto& [face, name] : body.named.faces) {
            bool hit = false;
            for (TopExp_Explorer e(face, picked.ShapeType()); e.More() && !hit; e.Next())
                hit = e.Current().IsPartner(picked);
            if (!hit)
                continue;
            // The name says which run, or which splice, and which wire where each is shown.
            const auto says = [&](const std::string& what) { return name.find(what) != std::string::npos; };
            for (const auto& s : f->route->segments) {
                const bool splice = std::ranges::any_of(s.nodes, [&](auto id) { return says("/Splice/" + key(id)); });
                if (!splice && !says(key(s.id)))
                    continue;
                const auto one = std::ranges::find_if(s.wires, [&](auto id) { return says(key(id)); });
                if (one != s.wires.end())
                    some.insert(*one);
                else
                    some.unite({s.wires.begin(), s.wires.end()});
            }
        }
    }
    return some.isEmpty() ? all : some;
}

QList<HarnessItem> harnessItems(const doc::PartModel& part) {
    const auto* feature = harnessFeature(part);
    if (!feature || !feature->routed)
        return {};
    const auto& graph = *feature->route;
    const auto& copy = *graph.snapshot;
    QSet<QUuid> devices, pins; // a pin has one terminal, however many wires are in it
    QMap<QString, double> cable;
    QMap<QString, QString> types;
    QMap<std::tuple<QString, QString, QString>, HarnessItem> list;
    const auto add = [&](QString kind, QString name, double length = 0, QString maker = {}) {
        auto& item = list[{kind, name, maker}];
        item.maker = maker;
        item.kind = kind;
        item.name = name;
        ++item.count;
        item.length += length;
    };
    for (const auto& w : graph.wires) {
        const auto row = copy.rows.value(w.id);
        for (const auto& e : {row.from, row.to}) {
            const auto name = e.partNumber.isEmpty() ? e.tag : e.partNumber;
            if (!devices.contains(e.device)) {
                devices.insert(e.device);
                add(QObject::tr("Connector"), name, 0, e.maker);
            }
            if (!pins.contains(e.pin)) {
                pins.insert(e.pin);
                add(QObject::tr("Terminal"), QObject::tr("for %1").arg(name));
            }
        }
        const auto length = feature->routed->cuts.value(w.id).cutLength;
        if (row.cable.isEmpty())
            add(QObject::tr("Wire"), (w.name + " " + w.colourCode).trimmed(), length);
        else {
            types[row.cable] = row.cableType.isEmpty() ? row.cable : row.cableType;
            cable[row.cable] = std::max(cable.value(row.cable), length);
        }
    }
    for (const auto& [tag, length] : cable.asKeyValueRange())
        add(QObject::tr("Cable"), types.value(tag), length);
    return list.values();
}

QSet<int> HarnessView::highlight(const QSet<QUuid>& wires) const {
    QSet<int> result;
    for (const auto& w : wires)
        for (int i : strokes.value(w))
            result.insert(i);
    return result;
}

HarnessView harnessView(const Project& p, const AssemblyModel& m) {
    checkAssembly(p, m);
    HarnessView out;
    const auto ends = terminals(p, m);
    const auto put = [&](HarnessLine line) {
        for (auto w : line.wires) {
            out.strokes[w].append(int(out.lines.size()));
            if (!line.owner.isNull())
                out.rows[line.owner].insert(w);
            if (!line.segment.isNull())
                out.rows[line.segment].insert(w);
        }
        out.lines.append(std::move(line));
    };
    QHash<QUuid, QUuid> belongs;
    QHash<QUuid, const Wire*> wires;
    for (const auto& wire : p.wires)
        wires.insert(wire.id, &wire);
    for (const auto& h : p.harnesses)
        for (auto id : h.wires)
            belongs[id] = h.id;
    for (const auto& c : m.components) {
        if (!c.part || c.suppressed)
            continue;
        const auto* f = harnessFeature(*c.part);
        if (!f || f->route->snapshot->project != p.id)
            continue;
        const auto& copy = *f->route->snapshot;
        if (harnessStale(p, *c.part))
            out.stale << copy.name;
        if (!f->routed)
            continue;
        for (const auto& s : f->route->segments) {
            const auto path = f->routed->paths.value(s.id);
            if (!path)
                continue;
            HarnessLine line{c.id, s.id};
            for (const auto id : s.wires) {
                const auto* w = wires.value(id);
                const auto row = copy.rows.value(id);
                if (w && belongs.value(id) == copy.harness && row.from.pin == w->from &&
                    row.to.pin == w->to && row.from.component == ends.ends.value(w->from).component &&
                    row.to.component == ends.ends.value(w->to).component)
                    line.wires << id;
            }
            if (line.wires.isEmpty())
                continue;
            if (!c.hidden)
                for (const auto& v : path->polyline(.1))
                    line.points.push_back(gp_Pnt(v.x(), v.y(), v.z()).Transformed(c.shown()));
            put(std::move(line));
        }
    }
    for (const auto& w : p.wires) {
        for (auto id : {w.from, w.to})
            for (auto occurrence : ends.ends.value(id).component)
                out.rows[occurrence].insert(w.id);
        if (out.strokes.contains(w.id))
            continue;
        out.unrouted << w.number;
        if (!ends.picks.contains(w.from) || !ends.picks.contains(w.to))
            continue;
        auto colour = w.colour;
        if (!colour)
            if (const auto* type = p.types.wire(w.type))
                colour = type->colour;
        put({{},
             {},
             {w.id},
             colour ? QColor::fromRgb(rgbOf(colour->main)) : QColor(128, 128, 128),
             {ends.picks.value(w.from).node.at, ends.picks.value(w.to).node.at}});
    }
    return out;
}

QString makeHarness(WiringDocument& d, AssemblyDocument& a, const QString& name, const QStringList& numbers,
                    const QString& file, double diameter) {
    checkAssembly(d.project(), a.model());
    if (!std::isfinite(diameter) || diameter < 0)
        refuse(QObject::tr("Give a positive outside diameter or use the wire type."));
    if (name.trimmed().isEmpty())
        refuse(QObject::tr("Give the harness a name."));
    if (QFileInfo::exists(file) || !file.endsWith(".blpart", Qt::CaseInsensitive))
        refuse(QObject::tr("Choose a new harness file ending in .blpart."));
    auto p = d.project();
    auto found = std::ranges::find(p.harnesses, name, &Harness::name);
    auto& h = found == p.harnesses.end() ? p.harnesses.emplaceBack() : *found;
    if (!h.part.id.isNull())
        refuse(QObject::tr("This harness already has a part. Use Update Harness."));
    h.name = name;
    for (const auto& number : numbers) {
        const auto it = std::ranges::find(p.wires, number, &Wire::number);
        if (it == p.wires.end())
            refuse(QObject::tr("No wire numbered %1.").arg(number));
        if (h.wires.contains(it->id))
            continue;
        if (it->locked)
            refuse(QObject::tr("Unlock wire %1 first.").arg(number));
        for (auto& other : p.harnesses)
            other.wires.removeOne(it->id);
        h.wires.append(it->id);
    }
    doc::PartModel part;
    part.units = a.units();
    part.properties.push_back({QStringLiteral("Part Number"), name});
    Component owner;
    owner.fixed = true;
    owner.file = QFileInfo(file).absoluteFilePath();
    owner.fileId = part.fileId;
    owner.name = assembly::componentName(a.model(), owner.file);
    h.part = {part.fileId, owner.file};
    checkProject(p);
    populate(p, h, a.model(), owner, part, diameter);
    doc::rebuild(part);
    checked(part);
    QString why;
    if (!doc::savePart(part, owner.file, &why))
        refuse(why);
    const auto label = QObject::tr("Make harness %1").arg(name);
    a.transact(label, [&](AssemblyModel& next) {
        next.components.push_back(owner);
        return true;
    });
    d.transact(label, [&](Project& next) {
        next = std::move(p);
        return true;
    });
    pairCreation(d, a, part.fileId, owner.id, label);
    return owner.file;
}

void refreshHarness(const Project& p, AssemblyDocument& a, doc::Document& part) {
    checkAssembly(p, a.model());
    const auto* f = harnessFeature(part.model());
    if (!f || f->route->snapshot->project != p.id)
        refuse(QObject::tr("Choose a harness of this project."));
    const auto& copy = *f->route->snapshot;
    const auto* h = named(p, copy.harness);
    if (!h || h->part.id != part.fileId())
        refuse(QObject::tr("The project no longer links to this part."));
    const auto& cs = a.model().components;
    const auto owner = std::ranges::find(cs, part.fileId(), &Component::fileId);
    if (owner == cs.end())
        refuse(QObject::tr("Put this harness in its assembly first."));
    a.watchPart(part);
    part.transact(
        QObject::tr("Update Harness"),
        [&](doc::PartModel& next) {
            populate(p, *h, a.model(), *owner, next, copy.fallbackDiameter);
            return true;
        },
        [](const doc::PartModel& built) {
            checked(built);
            return true;
        });
}
} // namespace bl::electrical
