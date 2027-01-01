#include "board/Parts.h"

#include "board/Component.h"

#include <QSet>

#include <algorithm>

namespace bl::board {

Parts::Parts(Design design) : m_design(std::move(design)) {
    m_components.reserve(m_design.circuit.components.size());
    for (const Component& c : std::as_const(m_design.circuit.components)) {
        m_components.insert(c.id, &c);
    }
    for (const Net& net : std::as_const(m_design.circuit.nets)) {
        for (const PinRef& pin : net.pins) {
            m_nets.insert(pin, net.id);
        }
    }
}

void Parts::follow(Design now) {
    const Circuit &was = m_design.circuit, &is = now.circuit;
    if (was.components.constData() == is.components.constData() && was.nets.constData() == is.nets.constData()) {
        m_design = std::move(now); // with the same lists, so what was found in them is still there
    } else {
        *this = Parts(std::move(now));
    }
}

TakenPart Parts::now(const Path& path, const Component& c) const {
    TakenPart part{referenceOf(m_design.circuit, c, path), c.value, c.footprint, m_design.footprints.value(c.footprint), {}};
    if (part.shape) {
        const FootprintChoice* table = m_design.choiceOf(c);
        PinRef pin{path, c.id, {}};
        part.pads.reserve(part.shape->pads.size());
        for (const Pad& pad : part.shape->pads) {
            pin.number = table ? table->pinOf(pad.number) : pad.number;
            part.pads.append({pin.number, pin.number.isEmpty() ? QUuid() : net(pin)});
        }
    }
    return part;
}

const Footprint* Parts::footprint(const Placement& placement) const {
    if (placement.taken) {
        return placement.taken->shape.get();
    }
    const Component* c = component(placement.component);
    if (!c) {
        return nullptr;
    }
    const auto it = m_design.footprints.constFind(c->footprint);
    return it == m_design.footprints.cend() ? nullptr : it->get();
}

std::vector<PlacedPad> Parts::pads(const Placement& placement) const {
    std::vector<PlacedPad> all;
    if (const Footprint* f = footprint(placement)) {
        const QList<TakenPad> joined = placement.taken ? placement.taken->pads : now(placement.path, *component(placement.component)).pads;
        all.reserve(static_cast<std::size_t>(f->pads.size()));
        for (int i = 0; i < f->pads.size(); ++i) {
            all.push_back({placement.place.apply(f->pads[i]), joined[i].net, i});
        }
    }
    return all;
}

std::vector<Print> Parts::prints(const Placement& placement) const {
    std::vector<Print> all;
    if (const Footprint* f = footprint(placement)) {
        const TakenPart* taken = placement.taken.get();
        const Component* c = taken ? nullptr : component(placement.component);
        const auto append = [&](const Print& print) {
            Print on = placement.place.apply(print, static_cast<int>(m_design.layout.stack.copper.size()));
            if (auto* words = std::get_if<PrintText>(&on.shape); words && words->text.contains(QLatin1Char('{'))) {
                words->text.replace(QLatin1String("{reference}"), taken ? taken->reference : referenceOf(m_design.circuit, *c, placement.path));
                words->text.replace(QLatin1String("{value}"), taken ? taken->value : c->value);
                // Turned about its middle where it would stand on its head, for those who look at its side of the board.
                const double seen = turnOf(placement.place.bottom ? -words->angle : words->angle);
                if (seen > 90.0 + 1e-6 && seen < 270.0 + 1e-6) {
                    words->angle = turnOf(words->angle + 180.0);
                }
            }
            all.push_back(std::move(on));
        };
        for (const Print& print : f->prints) {
            if (const auto* label = std::get_if<PrintText>(&print.shape)) {
                if (placement.referenceText && label->text == "{reference}") continue;
                if (placement.valueText && label->text == "{value}") continue;
            }
            append(print);
        }
        for (const auto* label : {&placement.referenceText, &placement.valueText})
            if (*label) append({{LayerKind::Silkscreen}, **label});
    }
    return all;
}

QList<Point> Parts::courtyard(const Placement& placement) const {
    QList<Point> outline;
    if (const Footprint* f = footprint(placement)) {
        for (const Point& p : f->courtyard) {
            outline << placement.place.apply(p);
        }
    }
    return outline;
}

planar::Bounds Parts::room(const Placement& placement) const {
    planar::Bounds box;
    const auto put = [&](const planar::Bounds& more) {
        if (!more.empty()) {
            box.add(more.low);
            box.add(more.high);
        }
    };
    for (const PlacedPad& pad : pads(placement)) {
        put(copperOf(pad.pad).bounds());
        put(holeOf(pad.pad).bounds());
    }
    for (const Print& print : prints(placement)) {
        put(areaOf(print).bounds());
    }
    for (const Point& p : courtyard(placement)) {
        box.add(p);
    }
    return box;
}

std::vector<PartUse> Parts::waiting() const {
    QSet<PinRef> placed;
    for (const Placement& p : m_design.layout.placements) {
        placed.insert({p.path, p.component, {}});
    }
    std::vector<PartUse> all = usesOf(m_design.circuit);
    std::erase_if(all, [&](const PartUse& use) { return placed.contains({use.path, use.component->id, {}}); });
    return all;
}

LayoutChange changesBetween(const Design& before, const Design& now) {
    LayoutChange change;
    const auto look = [](const auto& a, const auto& b, std::vector<QUuid>& found) {
        std::remove_cvref_t<decltype(a)>::differences(a, b, [&](const QUuid& id) { found.push_back(id); });
    };
    const Layout &was = before.layout, &is = now.layout;
    change.stack = !(was.stack == is.stack);
    change.form = before.form.shape != now.form.shape;
    look(was.placements, is.placements, change.placements);
    look(was.tracks, is.tracks, change.tracks);
    look(was.vias, is.vias, change.vias);
    look(was.areas, is.areas, change.areas);
    look(was.drawings, is.drawings, change.drawings);
    look(was.keepOuts, is.keepOuts, change.keepOuts);

    // What the circuit and the footprints change for parts that stay where they are, as long as these have nothing of their own.
    if (std::ranges::all_of(is.placements, [](const Placement& p) { return p.taken != nullptr; })) {
        return change;
    }
    QSet<QUuid> components;
    QSet<PinRef> uses; // without a number
    const Circuit &old = before.circuit, &made = now.circuit;
    if (old.components.constData() != made.components.constData()) {
        QHash<QUuid, const Component*> known;
        known.reserve(old.components.size());
        for (const Component& c : old.components) {
            known.insert(c.id, &c);
        }
        for (const Component& c : made.components) {
            const Component* o = known.value(c.id);
            if (o && (o->footprint != c.footprint || o->reference != c.reference || o->value != c.value || o->references != c.references ||
                      o->part != c.part)) {
                components.insert(c.id);
            }
        }
    }
    if (before.footprints != now.footprints) { // by address: the copies are never changed
        for (const Component& c : made.components) {
            const auto one = before.footprints.value(c.footprint), other = now.footprints.value(c.footprint);
            if (one != other && !(one && other && *one == *other)) {
                components.insert(c.id);
            }
        }
    }
    if (before.parts != now.parts) {
        for (const Component& c : made.components) {
            const FootprintChoice *one = before.choiceOf(c), *other = now.choiceOf(c);
            if (one != other && !(one && other && one->pins == other->pins && one->alone == other->alone)) {
                components.insert(c.id);
            }
        }
    }
    if (old.nets.constData() != made.nets.constData()) {
        QHash<QUuid, const Net*> known;
        known.reserve(old.nets.size());
        for (const Net& net : old.nets) {
            known.insert(net.id, &net);
        }
        const auto differ = [&](const QList<PinRef>& some, const QList<PinRef>& others) {
            const QSet<PinRef> have(others.begin(), others.end());
            for (const PinRef& pin : some) {
                if (!have.contains(pin)) {
                    uses.insert({pin.path, pin.component, {}});
                }
            }
        };
        for (const Net& net : made.nets) {
            const Net* o = known.take(net.id);
            if (!o || o->pins != net.pins) {
                differ(net.pins, o ? o->pins : QList<PinRef>());
                differ(o ? o->pins : QList<PinRef>(), net.pins);
            }
        }
        for (const Net* gone : std::as_const(known)) {
            differ(gone->pins, {});
        }
    }
    // The name of a box is part of the references in it.
    const bool boxes = old.pages.constData() != made.pages.constData();
    if (components.isEmpty() && uses.isEmpty() && !boxes) {
        return change;
    }
    const QSet<QUuid> listed(change.placements.begin(), change.placements.end());
    for (const Placement& p : is.placements) {
        const auto renamed = [&] {
            const Component *a = component(old, p.component), *b = component(made, p.component);
            return a && b && referenceOf(old, *a, p.path) != referenceOf(made, *b, p.path);
        };
        if (!p.taken && !listed.contains(p.id) && (components.contains(p.component) || uses.contains({p.path, p.component, {}}) ||
                                       (boxes && !p.path.isEmpty() && renamed()))) {
            change.placements.push_back(p.id);
        }
    }
    return change;
}

} // namespace bl::board
