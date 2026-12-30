#pragma once

// Designs whose nets have names, for tests, benchmarks and pictures: a page is drawn as the tools of the window draw it.

#include "bench/CircuitFixture.h"
#include "board/BusJoin.h"

namespace bl::bench {

// The symbols of CircuitFixture.h with bodies, so that they stand on pages of designs.
inline electrical::Symbol boxOf(const QString& name, const QString& prefix, const QList<electrical::Pin>& pins, Point low, Point high) {
    electrical::Symbol symbol{.name = name, .title = name, .prefix = prefix};
    electrical::SymbolUnit unit;
    unit.pins = pins;
    const auto mm = [](Point p) { return drawing::P2{planar::toMm(p.x), planar::toMm(p.y)}; };
    const drawing::P2 a = mm(low), c = mm(high);
    unit.iec.push_back({drawing::Curve2::polyline({a, {c.x, a.y}, c, {a.x, c.y}, a})});
    unit.fields = {{"reference", {(a.x + c.x) / 2, c.y + 0.8}}, {"value", {(a.x + c.x) / 2, a.y - 2.6}}};
    symbol.units.append(unit);
    return symbol;
}

// Eight pins on each side: D0 to D7 on the left and A0 to A7 on the right, from the top.
inline electrical::Symbol busChip() {
    QList<electrical::Pin> pins;
    for (int i = 0; i < 16; ++i) {
        const bool left = i < 8;
        pins.append({QString::number(i + 1), (left ? "D" : "A") + QString::number(i % 8), electrical::PinKind::Bidirectional,
                     on(left ? -5 : 5, 7 - 2 * (i % 8)), left ? electrical::Side::Left : electrical::Side::Right, 2 * kGrid});
    }
    return boxOf("bus-chip", "U", pins, on(-3, -8), on(3, 8));
}

inline Design designOf(Circuit circuit) {
    Design design = newDesign({}, drawing::DraftingStandard::Iso);
    const Symbols source;
    for (const char* name : {"two", "chip"}) {
        const bool chip = QLatin1String(name) == QLatin1String("chip");
        QList<electrical::Pin> pins;
        for (electrical::Pin pin : source.pins(name, 1)) {
            pin.side = pin.at.x < 0 ? electrical::Side::Left : electrical::Side::Right;
            pin.length = kGrid / 2;
            pins.append(pin);
        }
        design.keep(boxOf(name, chip ? "U" : "R", pins, chip ? on(-2, -8) : on(0, 0) - Point{kGrid / 2, kGrid / 4},
                          chip ? on(2, 8) : on(0, 0) + Point{kGrid / 2, kGrid / 4}));
    }
    design.circuit = std::move(circuit);
    settle(design);
    return design;
}

struct NetPage {
    Design design = newDesign({}, drawing::DraftingStandard::Iso);
    int number = 0; // the page that is drawn on

    NetPage() { design.keep(busChip()); }
    Page& page() { return design.circuit.pages[number]; }
    const QUuid& id() { return page().id; }
    void next(const QString& name) {
        addPage(design, name);
        number = static_cast<int>(design.circuit.pages.size()) - 1;
    }
    QUuid part(const QString& symbol, const QString& reference, Point at, int turns = 0, const QString& value = {}) {
        if (!design.symbols->find(symbol)) {
            design.keep(*electrical::standardSymbols().find(symbol));
        }
        Component c{.id = QUuid::createUuid(), .reference = reference, .value = value, .symbol = symbol};
        design.circuit.components.append(c);
        page().symbols.append({QUuid::createUuid(), c.id, 1, {at, turns}});
        return page().symbols.last().id;
    }
    void wire(const std::vector<Point>& path) { electrical::addWire(page(), path); }
    void bus(const std::vector<Point>& path) { electrical::addBus(page(), path); }
    QUuid label(const QString& text, Point at, bool onPage = false) { return addLabel(design, id(), at, text, onPage); }
    QUuid supply(const QString& name, Point at, const char* symbol = "supply") {
        return addSupply(design, id(), {at}, name, *electrical::standardSymbols().find(QLatin1String(symbol)));
    }
    void mark(Point at) { page().openMarks.append({QUuid::createUuid(), at}); }
    Point pin(const QString& name) { // "U1.3"
        const auto pinsOf = pinsIn(design);
        for (const Page& on : design.circuit.pages) {
            for (const electrical::PlacedSymbol& s : on.symbols) {
                for (const electrical::Pin& p : pinsOf(s)) {
                    if (component(design.circuit, s.part)->reference + "." + p.number == name) {
                        return s.pose.apply(p.at);
                    }
                }
            }
        }
        return {-1, -1};
    }
    QUuid busLine() {
        const auto it = std::ranges::find_if(page().lines, &electrical::Line::bus);
        return it == page().lines.end() ? QUuid() : it->id;
    }
};

// A signal of a large circuit that stands on many pages gets another name.
struct RenameTrial {
    Design before;
    QUuid net;
    qsizetype written = 0; // so often

    explicit RenameTrial(int parts) : before(designOf(circuitOf(parts))) {
        QHash<QString, qsizetype> times;
        for (const Page& page : before.circuit.pages) {
            for (const electrical::Label& label : page.labels) {
                ++times[label.text];
            }
        }
        for (const Net& one : before.circuit.nets) {
            if (times.value(one.name) > written) {
                written = times.value(one.name);
                net = one.id;
            }
        }
    }
    Renaming run(Design& next) const { return renameNet(next, net, QStringLiteral("RENAMED")); }
    bool right(const Renaming& done, const Design& next) const {
        const auto pinsOf = [](const Design& design) { // by the ids of the nets
            QHash<QUuid, QList<PinRef>> all;
            for (const Net& one : design.circuit.nets) {
                all.insert(one.id, one.pins);
            }
            return all;
        };
        const auto now = std::ranges::find(next.circuit.nets, net, &Net::id);
        return done.problem.isEmpty() && done.effect.empty() && written > 1 && done.places.size() == written &&
               now != next.circuit.nets.end() && now->name == QStringLiteral("RENAMED") && pinsOf(next) == pinsOf(before);
    }
};

} // namespace bl::bench
