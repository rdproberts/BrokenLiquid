#include "electrical/RouteDraft.h"

#include "assembly/AssemblyDocument.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "route/Bundle.h"

#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <QFileInfo>
#include <QSet>
#include <algorithm>
#include <stdexcept>

namespace bl::electrical {
namespace {
using Kind = doc::RouteNode::Kind;
using Link = doc::ExternalReference;
[[noreturn]] void refuse(const QString& why) {
    throw std::invalid_argument(why.toStdString());
}
} // namespace

doc::RouteWire routeWire(const QString& name, std::optional<electrical::WireColour> colour) {
    const auto& table = electrical::standardWires();
    const electrical::SheetData* sheet = nullptr;
    if (auto* w = table.wire(name)) {
        sheet = w;
        if (!colour)
            colour = w->colour;
    } else if (auto* c = table.cable(name)) {
        sheet = c;
        if (!colour)
            colour = c->jacket;
    }
    if (!sheet || !sheet->diameter)
        refuse(QObject::tr("Choose a wire or cable with an outside diameter instead of %1.").arg(name));
    return routeWire(*sheet, colour);
}

doc::RouteWire routeWire(const SheetData& data, std::optional<WireColour> colour) {
    const auto* sheet = &data;
    if (!sheet->diameter || !(*sheet->diameter > 0))
        refuse(QObject::tr("Give %1 an outside diameter.").arg(sheet->name));
    doc::RouteWire wire;
    wire.name = sheet->name;
    wire.source = sheet->source;
    wire.diameter = *sheet->diameter;
    if (sheet->fixedBend)
        wire.fixedBend = sheet->fixedBend->mm(wire.diameter);
    if (sheet->movingBend)
        wire.movingBend = sheet->movingBend->mm(wire.diameter);
    if (colour) {
        wire.colourCode = electrical::codeOf(*colour);
        wire.colour = QColor::fromRgb(electrical::rgbOf(colour->main));
        if (colour->second)
            wire.stripe = QColor::fromRgb(electrical::rgbOf(*colour->second));
    }
    return wire;
}

void RouteDraft::open(const doc::PartModel& part, const doc::Feature& feature) {
    if (!feature.route || feature.route->segments.size() != 1)
        refuse(QObject::tr("Choose a single run to edit."));
    const auto& graph = *feature.route;
    editing = feature.id;
    defaults = part.routeDefaults;
    individual = graph.individual;
    wires = graph.wires;
    run = graph.segments.front();
    points.clear();
    for (const auto& id : run.nodes) {
        auto it = std::ranges::find(graph.nodes, id, &doc::RouteNode::id);
        if (it == graph.nodes.end())
            refuse(QObject::tr("The route has a missing point."));
        RoutePick p;
        p.node = feature.routed ? feature.routed->nodes.value(id) : *it;
        auto link = std::ranges::find(part.external, p.node.link, &Link::id);
        if (link != part.external.end())
            p.source = *link;
        if (const auto* c = part.feature(p.node.connection))
            p.label = c->name;
        if (!p.node.pin.isEmpty())
            p.label += QObject::tr(" Pin %1").arg(p.node.pin);
        points.push_back(p);
    }
    measureBundle();
}

void RouteDraft::measureBundle() {
    std::vector<double> diameters;
    m_minimum = 0;
    for (const auto& w : wires) {
        diameters.push_back(w.diameter);
        m_minimum = std::max(m_minimum, doc::requiredBend(w, doc::cutOf(w, defaults.get())));
    }
    m_diameter = route::bundleDiameter(diameters);
}

void RouteDraft::choose(const QString& type, int count) {
    if (count < 1)
        refuse(QObject::tr("Choose at least one wire."));
    const auto wire = routeWire(type);
    std::vector<doc::RouteWire> selected(count, wire);
    for (size_t i = 0; i < selected.size(); ++i) {
        selected[i].id = i < wires.size() ? wires[i].id : QUuid::createUuid();
        if (i < wires.size())
            selected[i].cut = wires[i].cut;
    }
    wires = std::move(selected);
    measureBundle();
}

void RouteDraft::colour(const QString& code) {
    const auto colour = wireColour(code);
    if (!colour && !code.isEmpty())
        refuse(QObject::tr("Use a wire colour such as RD or GNYE."));
    for (auto& w : wires) {
        const auto choice = routeWire(w.name, colour);
        w.colour = choice.colour;
        w.stripe = choice.stripe;
        w.colourCode = choice.colourCode;
    }
}

void RouteDraft::insert(int index, RoutePick pick) {
    if (index < 0 || index > int(points.size()))
        refuse(QObject::tr("Choose a position on the route."));
    if (std::ranges::any_of(points, [&](const auto& p) { return p.node.id == pick.node.id; }))
        refuse(QObject::tr("This guide is already in the route."));
    points.insert(points.begin() + index, std::move(pick));
}

void RouteDraft::remove(int index) {
    if (index >= 0 && index < int(points.size()))
        points.erase(points.begin() + index);
}

void RouteDraft::reorder(int from, int to) {
    if (from == to || from < 0 || to < 0 || std::max(from, to) >= int(points.size()))
        return;
    auto p = points[from];
    remove(from);
    insert(to, std::move(p));
}

bool RouteDraft::drag(int index, gp_Pnt at) {
    if (index < 0 || index >= int(points.size()))
        return false;
    auto& p = points[index];
    if (p.node.kind != Kind::Free)
        return false;
    if (!p.face.IsNull()) {
        BRepExtrema_DistShapeShape nearest(BRepBuilderAPI_MakeVertex(at).Vertex(), p.face);
        if (!nearest.IsDone() || !nearest.NbSolution())
            return false;
        at = nearest.PointOnShape2(1);
    }
    p.node.at = at;
    return true;
}

int RouteDraft::split(int after, gp_Pnt at) {
    if (after < 0 || after + 1 >= int(points.size()))
        refuse(QObject::tr("Choose a segment."));
    RoutePick p;
    p.node.at = at;
    insert(after + 1, p);
    return after + 1;
}

QString RouteDraft::problem() const {
    if (wires.empty())
        return QObject::tr("Choose a wire or cable.");
    if (points.size() < 2)
        return QObject::tr("Pick two ends.");
    for (size_t i = 0; i < points.size(); ++i) {
        const auto kind = points[i].node.kind;
        if (i == 0 || i + 1 == points.size()) {
            if (kind == Kind::Clip)
                return QObject::tr("Continue past the clip to a pin or point.");
        } else if (kind == Kind::Pin)
            return QObject::tr("Use pins at the ends and clips in between.");
        if (i && points[i - 1].node.at.IsEqual(points[i].node.at, 1e-7))
            return QObject::tr("Move the two coincident guides apart.");
    }
    return {};
}

double RouteDraft::radius() const {
    return std::max({run.radius, m_minimum, m_diameter / 2 + 1e-4});
}

route::Path RouteDraft::preview() const {
    std::vector<route::Guide> guides;
    for (const auto& p : points) {
        const auto& a = p.node.at;
        route::Guide g{{a.X(), a.Y(), a.Z()}, {}, p.node.straight};
        if (const auto& d = p.node.direction)
            g.direction = route::Vector(d->X(), d->Y(), d->Z());
        guides.push_back(g);
    }
    for (size_t i = 1; i + 1 < guides.size(); ++i) {
        auto& axis = guides[i].direction;
        if (axis && points[i].node.kind == Kind::Clip &&
            axis->dot(guides[i + 1].point - guides[i - 1].point) < 0)
            *axis = -*axis;
    }
    return route::fit(guides, run.smooth ? route::Style::Smooth : route::Style::Straight, radius());
}

QUuid RouteDraft::apply(doc::PartModel& part, const assembly::AssemblyModel* context,
                        const assembly::Component* owner) const {
    if (auto why = problem(); !why.isEmpty())
        refuse(why);
    auto graph = std::make_shared<doc::RouteGraph>();
    graph->individual = individual;
    graph->wires = wires;
    auto& s = graph->segments.emplace_back(run);
    s.wires.clear();
    s.nodes.clear();
    for (const auto& w : wires)
        s.wires.push_back(w.id);
    QSet<QUuid> links;
    for (const auto& p : points) {
        graph->nodes.push_back(p.node);
        s.nodes.push_back(p.node.id);
        if (p.source)
            links.insert(p.source->id);
    }
    auto* f = part.feature(editing);
    if (!editing.isNull() && (!f || !f->route))
        refuse(QObject::tr("The edited route is no longer available."));
    if (!f) {
        const int where = part.rollback < 0 ? int(part.features.size()) : part.rollback++;
        f = &*part.features.emplace(part.features.begin() + where);
        f->type = doc::FeatureType::Route;
        f->name = QStringLiteral("Route%1").arg(++part.routeCount);
    }
    if (f->route) graph->snapshot = f->route->snapshot;
    f->route = graph;
    f->body = s.id;
    const auto id = f->id;
    std::erase_if(part.external, [&](const Link& link) {
        return link.feature == id && link.kind == Link::Kind::Route && !links.contains(link.id);
    });
    for (const auto& pick : points) {
        if (!pick.source)
            continue;
        auto link = *pick.source;
        if (std::ranges::find(part.external, link.id, &Link::id) != part.external.end())
            continue;
        if (!context || !owner)
            refuse(QObject::tr("Edit this harness in its assembly to link the pin."));
        link.feature = id;
        if (auto why = assembly::addReference(*context, *owner, part, link); !why.isEmpty())
            refuse(why);
    }
    return id;
}

std::vector<RoutePick> routeTargets(const doc::PartModel* part, const assembly::AssemblyModel* assembly,
                                    const assembly::Component* owner) {
    std::vector<RoutePick> picks;
    const auto collect = [&](const doc::PartModel& source, const gp_Trsf& placement, const QString& prefix,
                             QUuid root, const std::vector<Link::Step>& inside) {
        for (const auto& c : source.connections) {
            const auto* f = source.feature(c.id);
            const auto make = [&](const QString& pin) {
                RoutePick p;
                p.label = prefix + (f ? f->name : QString());
                p.node.connection = c.id;
                p.node.kind = c.kind == doc::ConnectionKind::Clip ? Kind::Clip : Kind::Pin;
                p.node.pin = pin;
                if (!pin.isEmpty())
                    p.label += QObject::tr(" Pin %1").arg(pin);
                if (!doc::locateRouteNode(p.node, source.connections, placement).isEmpty())
                    return;
                if (!root.isNull()) {
                    auto& link = p.source.emplace();
                    link.kind = Link::Kind::Route;
                    link.source = root;
                    link.inside = inside;
                    link.datum.feature = c.id;
                    p.node.link = link.id;
                }
                picks.push_back(std::move(p));
            };
            if (c.kind == doc::ConnectionKind::Clip)
                make({});
            else
                for (const auto& pin : c.pins)
                    make(pin.number);
        }
    };
    if (part)
        collect(*part, {}, {}, {}, {});
    if (!assembly)
        return picks;
    const auto visit = [&](const auto& self, const assembly::Component& c, const gp_Trsf& base, QString path,
                           QUuid root, const std::vector<Link::Step>& inside) -> void {
        if (!c.part || c.suppressed || c.hidden || (owner && c.id == owner->id))
            return;
        const auto at = base * c.placement.trsf();
        path += c.name + "/";
        if (!c.assembly)
            collect(*c.part, at, path, root, inside);
        else
            for (const auto& child : c.assembly->components) {
                auto next = inside;
                next.push_back({child.id, child.fileId});
                self(self, child, at, path, root, next);
            }
    };
    const auto base = owner ? owner->placement.trsf().Inverted() : gp_Trsf{};
    for (const auto& c : assembly->components)
        visit(visit, c, base, {}, c.id, {});
    return picks;
}

QString saveHarness(assembly::AssemblyDocument& a, const RouteDraft& draft, const QString& file) {
    if (QFileInfo::exists(file) || !file.endsWith(".blpart", Qt::CaseInsensitive))
        return QObject::tr("Choose a new harness file ending in .blpart.");
    doc::PartModel part;
    part.units = a.units();
    assembly::Component c;
    c.file = QFileInfo(file).absoluteFilePath();
    c.name = assembly::componentName(a.model(), c.file);
    c.fixed = true;
    c.fileId = part.fileId;
    const auto id = draft.apply(part, &a.model(), &c);
    doc::rebuild(part);
    const auto* f = part.feature(id);
    if (!f->routed)
        return f->message;
    QString why;
    if (!doc::savePart(part, c.file, &why))
        return why;
    a.transact(QObject::tr("Route Cable"), [&](assembly::AssemblyModel& model) {
        model.components.push_back(c);
        return true;
    });
    return {};
}

} // namespace bl::electrical
