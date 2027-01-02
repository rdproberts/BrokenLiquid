#include "board/Chosen.h"

#include "board/LayoutEdit.h"
#include "board/NetEdit.h"
#include "board/PageEdit.h"
#include "board/SolidBoard.h"
#include "board/SolidPrint.h"
#include "board/Taken.h"

#include <QCoreApplication>

#include <algorithm>

namespace bl::board {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("Chosen", text); }

PinRef partOf(const Path& path, const QUuid& component) { return {path, component, {}}; }

// To the line of a pin, from where it ends to the body of its symbol.
double distanceTo(const Pin& pin, const electrical::Pose& pose, Point at) {
    const Point inward = pin.side == electrical::Side::Left    ? Point{pin.length, 0}
                         : pin.side == electrical::Side::Right ? Point{-pin.length, 0}
                         : pin.side == electrical::Side::Top   ? Point{0, -pin.length}
                                                               : Point{0, pin.length};
    const Point end = pose.apply(pin.at), body = pose.apply(pin.at + inward);
    const double x = static_cast<double>(body.x - end.x), y = static_cast<double>(body.y - end.y), square = x * x + y * y;
    const double dx = static_cast<double>(at.x - end.x), dy = static_cast<double>(at.y - end.y);
    const double share = square > 0.0 ? std::clamp((dx * x + dy * y) / square, 0.0, 1.0) : 0.0;
    return std::hypot(dx - share * x, dy - share * y);
}

// Adds the nets that the pins are on.
void addNets(const Circuit& circuit, Chosen& chosen) {
    if (chosen.pins.isEmpty()) {
        return;
    }
    for (const Net& net : circuit.nets) {
        if (std::ranges::any_of(net.pins, [&](const PinRef& pin) { return chosen.pins.contains(pin); })) {
            chosen.nets.insert(net.id);
        }
    }
}

void grow(Bounds& box, const Bounds& more) {
    if (!more.empty()) {
        box.add(more.low);
        box.add(more.high);
    }
}

} // namespace

void Chosen::add(const Chosen& more) {
    parts.unite(more.parts);
    pins.unite(more.pins);
    nets.unite(more.nets);
}

void Choice::set(Chosen chosen, const QObject* by) {
    if (chosen == m_chosen) {
        return;
    }
    m_chosen = std::move(chosen);
    emit changed(by);
}

void Choice::follow(const Design& now, const QHash<QUuid, QUuid>& replaced) {
    if (m_chosen.isEmpty()) {
        return;
    }
    QSet<QUuid> components, nets;
    for (const Component& c : now.circuit.components) {
        components.insert(c.id);
    }
    for (const Placement& p : now.layout.placements) { // the circuit may have it no more
        components.insert(p.component);
    }
    for (const Net& net : now.circuit.nets) {
        nets.insert(net.id);
    }
    for (const TakenNet& net : now.layout.nets) {
        nets.insert(net.id);
    }
    const auto gone = [&](const PinRef& one) { return !components.contains(one.component); };
    m_chosen.parts.removeIf(gone);
    m_chosen.pins.removeIf(gone);
    QSet<QUuid> left;
    for (const QUuid& net : std::as_const(m_chosen.nets)) {
        const QUuid is = nets.contains(net) ? net : replaced.value(net);
        if (!is.isNull()) {
            left.insert(is);
        }
    }
    m_chosen.nets = left;
}

// --- what a pick means ----------------------------------------------------------------------------------

Chosen chosenOnPage(const Design& design, const Drawn& drawn, const QUuid& page, const QSet<QUuid>& items) {
    Chosen out;
    const int number = pageAt(design.circuit, page);
    if (number < 0 || items.isEmpty()) {
        return out;
    }
    const Page& on = design.circuit.pages.at(number);
    QSet<QUuid> symbols = items, components, boxes;
    for (const QUuid& id : items) {
        if (const auto text = textOf(design, on, id)) {
            symbols.insert(text->symbol);
        }
    }
    for (const electrical::PlacedSymbol& s : on.symbols) {
        if (symbols.contains(s.id)) {
            components.insert(s.part);
        }
    }
    for (const electrical::BlockUse& use : on.uses) {
        if (items.contains(use.id)) {
            boxes.insert(use.id);
        }
    }
    if (!components.isEmpty() || !boxes.isEmpty()) {
        for (const PartUse& use : usesOf(design.circuit)) {
            if (components.contains(use.component->id) || std::ranges::any_of(use.path, [&](const QUuid& step) { return boxes.contains(step); })) {
                out.parts.insert(partOf(use.path, use.component->id));
            }
        }
    }
    const auto takeNets = [&](const QUuid& line) {
        for (const QUuid& net : drawn.wireNets.values(line)) {
            out.nets.insert(net);
        }
    };
    for (const electrical::Line& line : on.lines) {
        if (items.contains(line.id)) {
            takeNets(line.id);
        }
    }
    const auto takeAt = [&](Point at) {
        const Meeting there = meetingAt(design, drawn, page, at);
        takeNets(there.line);
        if (!there.net.isNull()) {
            out.nets.insert(there.net);
        }
    };
    for (const electrical::Label& l : on.labels) {
        if (items.contains(l.id)) {
            takeAt(l.at);
        }
    }
    for (const electrical::Supply& s : on.supplies) {
        if (items.contains(s.id)) {
            takeAt(s.pose.at);
        }
    }
    for (const electrical::Junction& j : on.junctions) {
        if (items.contains(j.id)) {
            takeAt(j.at);
        }
    }
    for (const electrical::OpenMark& m : on.openMarks) {
        if (items.contains(m.id)) {
            out.add(chosenPin(design, page, m.at, 0));
        }
    }
    return out;
}

Chosen chosenPin(const Design& design, const QUuid& page, Point at, Length reach) {
    Chosen out;
    const int number = pageAt(design.circuit, page);
    if (number < 0) {
        return out;
    }
    const auto pinsOf = pinsIn(design);
    QUuid component;
    QString name;
    double nearest = static_cast<double>(reach);
    for (const electrical::PlacedSymbol& s : design.circuit.pages.at(number).symbols) {
        const Point way = at - s.pose.at;
        if (std::max(std::abs(way.x), std::abs(way.y)) > electrical::kSymbolLimit + reach) {
            continue;
        }
        for (const Pin& pin : pinsOf(s)) {
            const double most = pin.length > 0 ? 0.5 * static_cast<double>(pin.length) : nearest; // from afar, the whole symbol is in reach
            if (const double distance = distanceTo(pin, s.pose, at); distance <= std::min(nearest, most)) {
                nearest = distance;
                component = s.part;
                name = pin.number;
            }
        }
    }
    if (component.isNull()) {
        return out;
    }
    for (const PartUse& use : usesOf(design.circuit)) {
        if (use.component->id == component) {
            out.pins.insert({use.path, component, name});
        }
    }
    addNets(design.circuit, out);
    return out;
}

Chosen chosenOnBoard(const Design& design, const QSet<QUuid>& items) {
    Chosen out;
    for (const QUuid& id : items) {
        if (const Placement* p = design.layout.placements.find(id)) {
            out.parts.insert(partOf(p->path, p->component));
        }
    }
    out.nets = netsOf(design.layout, items);
    return out;
}

static Chosen padOf(const Design& design, const Placement& p, int pad) {
    Chosen out;
    const TakenPart part = takenOf(design, p);
    if (pad >= 0 && pad < part.pads.size()) {
        if (const TakenPad& taken = part.pads.at(pad); !taken.pin.isEmpty()) {
            out.pins.insert({p.path, p.component, taken.pin});
            if (!taken.net.isNull()) {
                out.nets.insert(taken.net);
            }
        }
    }
    return out;
}

Chosen chosenPad(const LayoutScene& scene, const QUuid& placement, Point at, Length reach, const Look& look) {
    const Placement* p = scene.design().layout.placements.find(placement);
    return p ? padOf(scene.design(), *p, scene.padAt(placement, at, reach, look)) : Chosen();
}

Chosen chosenLead(const LayoutScene& scene, const PinRef& lead) {
    if (lead.number.isEmpty()) {
        return {};
    }
    for (const Placement& p : scene.design().layout.placements) {
        if (p.component != lead.component || p.path != lead.path) {
            continue;
        }
        for (const PlacedPad& pad : scene.parts().pads(p)) {
            if (pad.pad.number == lead.number) {
                return padOf(scene.design(), p, pad.index);
            }
        }
    }
    return {};
}

Chosen chosenOnFace(const LayoutScene& scene, Point at, bool bottom) {
    Look look = lookOf(scene.design().layout.stack);
    const int copper = sceneLayer(Layer{LayerKind::Copper, bottom});
    for (LayerLook& layer : look.layers) {
        layer.visible = layer.layer == copper;
    }
    look.fromBelow = bottom;
    QUuid net;
    for (const int n : scene.scene().at(at, 0, look.frontToBack())) {
        const Shape& shape = scene.scene().shape(n);
        if (Chosen pad = chosenPad(scene, shape.id, at, 0, look); !pad.isEmpty()) {
            return pad; // also where a track ends on it
        }
        if (net.isNull()) {
            net = shape.group;
        }
    }
    return net.isNull() ? Chosen() : Chosen{.nets = {net}};
}

// --- what of it a view shows ----------------------------------------------------------------------------

PageShows shownOn(const Design& design, const Drawn& drawn, const Page& page, const Chosen& chosen) {
    PageShows out;
    if (chosen.isEmpty()) {
        return out;
    }
    QSet<QUuid> parts, steps;
    for (const PinRef& part : chosen.parts) {
        parts.insert(part.component);
        for (const QUuid& step : part.path) {
            steps.insert(step);
        }
    }
    QHash<QUuid, QSet<QString>> pins, ends; // by component
    for (const PinRef& pin : chosen.pins) {
        pins[pin.component].insert(pin.number);
        for (const QUuid& step : pin.path) {
            steps.insert(step);
        }
    }
    for (const Net& net : design.circuit.nets) {
        if (chosen.nets.contains(net.id)) {
            for (const PinRef& pin : net.pins) {
                ends[pin.component].insert(pin.number);
            }
        }
    }
    const auto pinsOf = pinsIn(design);
    for (const electrical::PlacedSymbol& s : page.symbols) {
        if (parts.contains(s.part)) {
            out.symbols.insert(s.id);
            out.box.add(s.pose.at);
        }
        const auto some = pins.constFind(s.part), others = ends.constFind(s.part);
        if (some == pins.cend() && others == ends.cend()) {
            continue;
        }
        for (const Pin& pin : pinsOf(s)) {
            const Point at = s.pose.apply(pin.at);
            if (some != pins.cend() && some->contains(pin.number)) {
                out.pins.push_back(at);
                out.box.add(at);
            } else if (others != ends.cend() && others->contains(pin.number)) {
                out.ends.push_back(at);
                out.box.add(at);
            }
        }
    }
    for (const electrical::BlockUse& use : page.uses) {
        if (steps.contains(use.id)) {
            out.boxes.insert(use.id);
            out.box.add(use.at);
            out.box.add(use.at + use.size);
        }
    }
    if (!chosen.nets.isEmpty()) {
        for (const electrical::Line& line : page.lines) {
            for (auto net = drawn.wireNets.constFind(line.id); net != drawn.wireNets.cend() && net.key() == line.id; ++net) {
                if (chosen.nets.contains(net.value())) {
                    out.lines.insert(line.id);
                    out.box.add(line.from);
                    out.box.add(line.to);
                    break;
                }
            }
        }
    }
    return out;
}

QUuid pageFor(const Design& design, const Drawn& drawn, const Chosen& chosen, const QUuid& now) {
    // A part goes before its nets, and where it is drawn before the box it is in.
    const auto worth = [&](const Page& page) {
        const PageShows shows = shownOn(design, drawn, page, chosen);
        return !shows.pins.empty() ? 4 : !shows.symbols.isEmpty() ? 3 : !shows.lines.isEmpty() || !shows.ends.empty() ? 2 : !shows.boxes.isEmpty() ? 1 : 0;
    };
    QUuid best;
    int most = 0;
    const int here = pageAt(design.circuit, now);
    if (here >= 0) {
        most = worth(design.circuit.pages.at(here));
        best = most > 0 ? now : QUuid();
    }
    for (const Page& page : design.circuit.pages) {
        if (page.id == now) {
            continue;
        }
        if (const int is = worth(page); is > most) {
            most = is;
            best = page.id;
        }
    }
    return best;
}

LayoutShows shownOn(const LayoutScene& scene, const Chosen& chosen) {
    LayoutShows out;
    if (chosen.isEmpty()) {
        return out;
    }
    const auto boxOf = [&](const QUuid& id) {
        for (const int n : scene.scene().of(id)) {
            grow(out.box, boundsOf(scene.scene().shape(n).figure));
        }
    };
    if (!chosen.parts.isEmpty() || !chosen.pins.isEmpty()) {
        for (const Placement& p : scene.design().layout.placements) {
            if (chosen.parts.contains(partOf(p.path, p.component))) {
                out.lit.insert(p.id);
                boxOf(p.id);
            }
            if (chosen.pins.isEmpty()) {
                continue;
            }
            const TakenPart part = takenOf(scene.design(), p);
            if (!std::ranges::any_of(part.pads, [&](const TakenPad& pad) { return chosen.pins.contains({p.path, p.component, pad.pin}); })) {
                continue;
            }
            for (const PlacedPad& pad : scene.parts().pads(p)) {
                if (pad.index < part.pads.size() && chosen.pins.contains({p.path, p.component, part.pads.at(pad.index).pin})) {
                    out.pads.push_back(pad.pad.at);
                    out.box.add(pad.pad.at);
                }
            }
        }
    }
    for (const QUuid& net : chosen.nets) {
        out.lit.insert(net);
        if (chosen.parts.isEmpty() && chosen.pins.isEmpty()) { // a supply goes all over the board, and its pin is what was meant
            boxOf(net);
        }
    }
    return out;
}

SolidShows shownOnSolid(const LayoutScene& scene, const Chosen& chosen) {
    SolidShows out;
    if (chosen.isEmpty()) {
        return out;
    }
    const Design& design = scene.design();
    QSet<PinRef> owners; // of the pins
    for (const PinRef& pin : chosen.pins) {
        owners.insert(partOf(pin.path, pin.component));
    }
    int above = 0, below = 0;
    if (!chosen.parts.isEmpty() || !owners.isEmpty()) {
        for (const Placement& p : design.layout.placements) {
            const PinRef part = partOf(p.path, p.component);
            if (chosen.parts.contains(part)) {
                out.parts.push_back(solidKey(p.path, p.component));
            }
            if (chosen.parts.contains(part) || owners.contains(part)) {
                ++(p.place.bottom ? below : above);
            }
        }
    }
    out.bottom = below > 0 && above == 0;

    const Stack& stack = design.layout.stack;
    const double top = planar::toMm(stack.thickness());
    const QList<Layer> copper = copperLayers(stack);
    const auto heightOf = [&](const Layer& layer) { // about, for those inside: they are seen through the board
        const int index = copperIndex(stack, layer);
        return copper.size() < 2 ? (layer.bottom ? -0.03 : top + 0.03) : top + 0.03 - (top + 0.06) * index / static_cast<double>(copper.size() - 1);
    };
    std::map<int, doc::PrintLayer> nets; // by the layer in the scene
    doc::PrintLayer pads[2];
    for (const bool bottom : {false, true}) {
        pads[bottom] = {doc::PrintLayer::Kind::Copper, kChosenPin, bottom ? -0.06 : top + 0.06, bottom, {}};
    }
    for (const QUuid& net : chosen.nets) {
        for (const int n : scene.scene().of(net)) {
            const Shape& shape = scene.scene().shape(n);
            const auto layer = boardLayer(shape.layer);
            if (!layer || layer->kind != LayerKind::Copper) {
                continue;
            }
            auto at = nets.find(shape.layer);
            if (at == nets.end()) {
                at = nets.emplace(shape.layer, doc::PrintLayer{doc::PrintLayer::Kind::Copper, kChosenNet, heightOf(*layer), layer->bottom, {}}).first;
            }
            if (scene.kindOf(shape.id) != LayoutKind::Area) {
                addFigure(shape.figure, at->second.shape);
            } else if (const auto* filled = std::get_if<Filled>(&shape.figure)) { // its edge alone: a whole plane would hide the rest
                constexpr Length kEdge = 150'000;
                constexpr std::size_t kMost = 4'000; // of a plane with thousands of holes, as much as is quickly drawn
                std::size_t drawn = 0;
                for (const auto& ring : filled->rings) {
                    for (std::size_t i = 0; i < ring.size() && drawn < kMost; ++i, ++drawn) {
                        addFigure(Stroke{ring[i], ring[(i + 1) % ring.size()], kEdge}, at->second.shape);
                    }
                }
            }
        }
    }
    for (const Placement& p : design.layout.placements) {
        if (owners.isEmpty() || !owners.contains(partOf(p.path, p.component))) {
            continue;
        }
        const TakenPart part = takenOf(design, p);
        for (const PlacedPad& pad : scene.parts().pads(p)) {
            if (pad.index >= part.pads.size() || !chosen.pins.contains({p.path, p.component, part.pads.at(pad.index).pin})) {
                continue;
            }
            for (const bool bottom : {false, true}) {
                if (pad.pad.hole || pad.pad.bottom == bottom) {
                    planar::addTriangles(copperOf(pad.pad), pads[bottom].shape);
                }
            }
        }
    }
    for (auto& [layer, print] : nets) {
        out.copper.push_back(std::move(print));
    }
    for (doc::PrintLayer& print : pads) {
        out.copper.push_back(std::move(print));
    }
    std::erase_if(out.copper, [](const doc::PrintLayer& layer) { return layer.shape.triangles.empty(); });
    return out;
}

// --- in words -------------------------------------------------------------------------------------------

namespace {

QHash<PinRef, QString> referencesOf(const Design& design, const Chosen& chosen) { // of the parts, and of those that have the pins
    QHash<PinRef, QString> names;
    QSet<PinRef> wanted = chosen.parts;
    for (const PinRef& pin : chosen.pins) {
        wanted.insert(partOf(pin.path, pin.component));
    }
    for (const PinRef& part : wanted) {
        if (const Component* c = component(design.circuit, part.component)) {
            names.insert(part, referenceOf(design.circuit, *c, part.path));
        }
    }
    for (const Placement& p : design.layout.placements) { // what the circuit has no more
        if (const PinRef part = partOf(p.path, p.component); wanted.contains(part) && !names.contains(part)) {
            names.insert(part, referenceOf(design, p));
        }
    }
    return names;
}

} // namespace

QString nameOf(const Design& design, const Chosen& chosen) {
    constexpr qsizetype kMost = 4; // written out
    const QHash<PinRef, QString> references = referencesOf(design, chosen);
    const auto told = [](QStringList names, const QString& many) {
        names.sort();
        return names.size() <= kMost ? names.join(QStringLiteral(", ")) : many;
    };
    QStringList out, names;
    for (const PinRef& pin : chosen.pins) {
        names << references.value(partOf(pin.path, pin.component)) + QLatin1Char('.') + pin.number;
    }
    if (!names.isEmpty()) {
        out << told(names, tr("%1 pins").arg(names.size()));
    } else if (!chosen.parts.isEmpty()) {
        for (const PinRef& part : chosen.parts) {
            names << references.value(part);
        }
        out << told(names, tr("%1 parts").arg(names.size()));
    }
    names.clear();
    for (const QUuid& net : chosen.nets) {
        names << netName(design, net);
    }
    if (!names.isEmpty()) {
        out << told(names, tr("%1 nets").arg(names.size()));
    }
    return out.join(QStringLiteral("   "));
}

QStringList notPlaced(const Design& design, const Chosen& chosen) {
    QSet<PinRef> missing = chosen.parts;
    for (const PinRef& pin : chosen.pins) {
        missing.insert(partOf(pin.path, pin.component));
    }
    for (const Placement& p : design.layout.placements) {
        missing.remove(partOf(p.path, p.component));
    }
    QStringList names;
    const QHash<PinRef, QString> references = missing.isEmpty() ? QHash<PinRef, QString>() : referencesOf(design, {.parts = missing});
    for (const PinRef& part : std::as_const(missing)) {
        names << references.value(part);
    }
    names.sort();
    return names;
}

} // namespace bl::board
