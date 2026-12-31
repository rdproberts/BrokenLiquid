#include "board/Taken.h"

#include "board/Parts.h"
#include "core/NameOrder.h"

#include <QSet>

#include <algorithm>

namespace bl::board {
namespace {

QHash<QUuid, const Net*> byId(const QList<Net>& nets) {
    QHash<QUuid, const Net*> all;
    all.reserve(nets.size());
    for (const Net& net : nets) {
        all.insert(net.id, &net);
    }
    return all;
}

// Calls f(net) for each net of the pads and the copper on a board. A net may come many times.
template <class F> void eachNet(const Layout& layout, F&& f) {
    for (const Placement& p : layout.placements) {
        if (p.taken) {
            for (const TakenPad& pad : p.taken->pads) {
                f(pad.net);
            }
        }
    }
    const auto copper = [&](const auto& things) {
        for (const auto& thing : things) {
            f(thing.net);
        }
    };
    copper(layout.tracks), copper(layout.vias), copper(layout.areas);
}

void give(Layout& layout, const QHash<QUuid, QUuid>& ids) {
    for (const Placement* p : layout.placements.sorted()) {
        if (p->taken && std::ranges::any_of(p->taken->pads, [&](const TakenPad& pad) { return ids.contains(pad.net); })) {
            TakenPart part = *p->taken;
            for (TakenPad& pad : part.pads) {
                pad.net = ids.value(pad.net, pad.net);
            }
            layout.placements.edit(QUuid(p->id), [&](Placement& now) { now.taken = std::make_shared<const TakenPart>(std::move(part)); });
        }
    }
    const auto of = [&](const auto& copper) { return ids.contains(copper.net); };
    const auto follow = [&](auto& copper) { copper.net = ids.value(copper.net); };
    layout.tracks.editIf(of, follow);
    layout.vias.editIf(of, follow);
    layout.areas.editIf(of, follow);
}

} // namespace

// --- as the board has it ---------------------------------------------------------------------------------

TakenPart takenOf(const Design& design, const Placement& placement) {
    if (placement.taken) {
        return *placement.taken;
    }
    const Component* c = component(design.circuit, placement.component);
    return c ? TakenPart{referenceOf(design.circuit, *c, placement.path), c->value, c->footprint, {}, {}} : TakenPart();
}

QString referenceOf(const Design& design, const Placement& placement) { return takenOf(design, placement).reference; }

QString netName(const Design& design, const QUuid& net) {
    if (const TakenNet* taken = design.layout.nets.find(net)) {
        return taken->name;
    }
    const auto& nets = design.circuit.nets;
    const auto it = net.isNull() ? nets.end() : std::ranges::find(nets, net, &Net::id);
    return it == nets.end() ? QString() : it->name;
}

QHash<QUuid, QString> netNames(const Design& design) {
    QHash<QUuid, QString> names;
    names.reserve(design.circuit.nets.size());
    for (const Net& net : design.circuit.nets) {
        names.insert(net.id, net.name);
    }
    for (const TakenNet& net : design.layout.nets) {
        names.insert(net.id, net.name);
    }
    return names;
}

QList<NamedNet> netsOnBoard(const Design& design) {
    QList<NamedNet> all = netsByName(design.circuit);
    if (design.layout.nets.isEmpty()) {
        return all;
    }
    QSet<QUuid> known;
    for (NamedNet& net : all) {
        known.insert(net.id);
        if (const TakenNet* taken = design.layout.nets.find(net.id)) {
            net.name = taken->name;
        }
    }
    for (const TakenNet* taken : design.layout.nets.sorted()) {
        if (!known.contains(taken->id)) {
            all.append({taken->name, 0, taken->id});
        }
    }
    std::ranges::stable_sort(all, [](const NamedNet& a, const NamedNet& b) { return compareNames(a.name, b.name) < 0; });
    return all;
}

QString classFor(const NetClasses& classes, const TakenNet& net) {
    return classes.contains(net.byHand) ? net.byHand : classes.of(Net{.id = net.id, .name = net.name});
}

// --- part of settle() ------------------------------------------------------------------------------------

void holdOn(Design& design, const QList<Net>& before, const NetClasses& classes) {
    Layout& layout = design.layout;
    const QList<Net>& nets = std::as_const(design.circuit).nets;
    const QHash<QUuid, const Net*> now = byId(nets);
    std::vector<const Net*> other; // called something else now, or gone
    for (const Net& net : before) {
        if (const Net* is = now.value(net.id); !is || is->name != net.name) {
            other.push_back(&net);
        }
    }
    if (other.empty() && layout.nets.isEmpty()) {
        return;
    }
    QSet<QUuid> used;
    eachNet(layout, [&](const QUuid& net) { used.insert(net); });
    used.remove(QUuid());
    for (const Net* net : other) {
        if (used.contains(net->id) && !layout.nets.contains(net->id)) {
            layout.nets.put({.id = net->id, .name = net->name, .byHand = classes.assigned.value(net->id)});
        }
    }

    // Where the pins of the nets that are gone went.
    std::vector<QUuid> gone;
    for (const TakenNet* net : layout.nets.sorted()) {
        if (used.contains(net->id) && !now.contains(net->id)) {
            gone.push_back(net->id);
        }
    }
    if (!gone.empty()) {
        QHash<PinRef, QUuid> netOf;
        for (const Net& net : nets) {
            for (const PinRef& pin : net.pins) {
                netOf.insert(pin, net.id);
            }
        }
        const QHash<QUuid, const Net*> was = byId(before);
        const auto heirsOf = [&](const Net& net) {
            QList<QUuid> heirs;
            for (const PinRef& pin : net.pins) {
                if (const QUuid heir = netOf.value(pin); !heir.isNull() && !heirs.contains(heir)) {
                    heirs.append(heir);
                }
            }
            std::ranges::sort(heirs);
            return heirs;
        };
        for (const QUuid& id : gone) {
            layout.nets.edit(id, [&](TakenNet& net) {
                if (const Net* last = was.value(id)) {
                    net.heirs = heirsOf(*last);
                    return;
                }
                QList<QUuid> heirs; // it was gone before: those of its heirs
                for (const QUuid& heir : std::as_const(net.heirs)) {
                    const Net* last = now.contains(heir) ? nullptr : was.value(heir);
                    for (const QUuid& next : last ? heirsOf(*last) : now.contains(heir) ? QList<QUuid>{heir} : QList<QUuid>()) {
                        if (!heirs.contains(next)) {
                            heirs.append(next);
                        }
                    }
                }
                std::ranges::sort(heirs);
                net.heirs = heirs;
            });
        }

        // Two nets that are joined and parted again are the same nets, and one of them has another id. As far as that goes nobody
        // has to be asked. For each net on the board: the one that all its pads are on now. Null: there are several, or none.
        QHash<QUuid, QUuid> goes;
        for (const Placement& p : layout.placements) {
            if (!p.taken || !component(design.circuit, p.component)) {
                continue;
            }
            for (const TakenPad& pad : p.taken->pads) {
                if (pad.net.isNull()) {
                    continue;
                }
                const QUuid to = netOf.value(PinRef{p.path, p.component, pad.pin});
                if (const auto it = goes.find(pad.net); it == goes.end()) {
                    goes.insert(pad.net, to);
                } else if (*it != to) {
                    *it = QUuid();
                }
            }
        }
        for (const QUuid& id : gone) { // with copper only
            if (const TakenNet* net = layout.nets.find(id); !goes.contains(id) && net->heirs.size() == 1) {
                goes.insert(id, net->heirs.first());
            }
        }
        QHash<QUuid, QUuid> renamed;
        for (const QUuid& id : gone) {
            QList<QUuid> chain{id}; // each takes the id of the next one, and the last a new one
            QUuid to = goes.value(id);
            while (!to.isNull() && used.contains(to) && !chain.contains(to)) {
                chain.append(to);
                to = goes.value(to);
            }
            if (to.isNull() || used.contains(to)) {
                continue;
            }
            for (const QUuid& one : std::as_const(chain)) {
                renamed.insert(one, goes.value(one));
                used.remove(one);
            }
            for (const QUuid& one : std::as_const(chain)) {
                used.insert(goes.value(one));
            }
        }
        if (!renamed.isEmpty()) {
            std::vector<TakenNet> named;
            for (const auto& [from, to] : renamed.asKeyValueRange()) {
                const TakenNet* taken = layout.nets.find(from);
                const Net* last = was.value(from);
                named.push_back({.id = to, .name = taken ? taken->name : last ? last->name : QString(), .byHand = taken ? taken->byHand : QString()});
            }
            for (const auto& [from, to] : renamed.asKeyValueRange()) {
                layout.nets.remove(from);
            }
            for (TakenNet& net : named) {
                layout.nets.put(std::move(net));
            }
            give(layout, renamed);
        }
    }
    tidyNets(design);
}

void tidyNets(Design& design) {
    Layout& layout = design.layout;
    layout.unclear.removeIf([&](const QUuid& id) { return !layout.tracks.contains(id) && !layout.vias.contains(id) && !layout.areas.contains(id); });
    if (layout.nets.isEmpty()) {
        return;
    }
    const QHash<QUuid, const Net*> now = byId(std::as_const(design.circuit).nets);
    QSet<QUuid> used;
    eachNet(layout, [&](const QUuid& net) { used.insert(net); });
    layout.nets.removeIf([&](const TakenNet& net) {
        const Net* is = now.value(net.id);
        return !used.contains(net.id) || (is && is->name == net.name);
    });
}

void takeNew(Design& design) {
    std::vector<QUuid> fresh;
    for (const Placement& p : std::as_const(design.layout).placements) {
        if (!p.taken) {
            fresh.push_back(p.id);
        }
    }
    if (fresh.empty()) {
        return;
    }
    const Parts parts(design);
    for (const QUuid& id : fresh) {
        const Placement& p = *design.layout.placements.find(id);
        if (const Component* c = parts.component(p.component)) {
            design.layout.placements.edit(id, [&](Placement& now) { now.taken = std::make_shared<const TakenPart>(parts.now(now.path, *c)); });
        } else {
            design.layout.placements.remove(id); // nobody knows what it was
        }
    }
}

void takeAll(Design& design) {
    design.layout.placements.editIf([](const Placement& p) { return p.taken != nullptr; }, [](Placement& p) { p.taken.reset(); });
    design.layout.nets = {};
    design.layout.unclear.clear();
    takeNew(design);
}

Layout withoutWhatAgrees(const Design& design) {
    Layout layout = design.layout;
    const Parts parts(design);
    const auto agrees = [&](const Placement& p) {
        const Component* c = p.taken ? parts.component(p.component) : nullptr;
        return c && *p.taken == parts.now(p.path, *c);
    };
    layout.placements.editIf(agrees, [](Placement& p) { p.taken.reset(); });
    return layout;
}

} // namespace bl::board
