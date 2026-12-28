#pragma once

// Boards for tests and benchmarks: the circuits of CircuitFixture.h with footprints, placed in rows and joined by tracks.

#include "bench/CircuitFixture.h"
#include "board/Parts.h"

namespace bl::bench {

// The fixture's symbols as symbols a design can keep.
inline electrical::Symbol symbolOf(const QString& name, int units) {
    static const Symbols source;
    electrical::Symbol s;
    s.name = s.title = name;
    s.prefix = QStringLiteral("X");
    for (int u = 1; u <= units; ++u) {
        electrical::SymbolUnit unit;
        for (const Pin& pin : source.pins(name, u)) {
            unit.pins.append(pin);
        }
        unit.iec.push_back({drawing::Curve2::line({-1, 0}, {1, 0})});
        s.units.append(unit);
    }
    return s;
}

inline Footprint twoPads() {
    Footprint f;
    f.name = QStringLiteral("0603");
    f.pads = {{.number = QStringLiteral("1"), .at = {-800'000, 0}, .size = {800'000, 900'000}},
              {.number = QStringLiteral("2"), .at = {800'000, 0}, .size = {800'000, 900'000}}};
    return f;
}
inline Footprint sixteenPads() { // eight on each side, numbered like the symbol
    Footprint f;
    f.name = QStringLiteral("SO-16");
    for (int i = 0; i < 16; ++i) {
        const int row = i < 8 ? i : 15 - i;
        f.pads << Pad{.number = QString::number(i + 1), .shape = PadShape::Rounded, .at = {i < 8 ? -2'700'000 : 2'700'000, 4'445'000 - row * 1'270'000},
                      .size = {1'500'000, 600'000}, .corner = 150'000};
    }
    return f;
}

// With everything placed and settled, and no copper yet.
inline Design boardOf(int parts) {
    Design d;
    d.circuit = circuitOf(parts);
    d.keep(symbolOf(QStringLiteral("two"), 1));
    d.keep(symbolOf(QStringLiteral("chip"), 1));
    d.keep(twoPads());
    d.keep(sixteenPads());
    QRandomGenerator random(2);
    const int columns = qMax(1, qRound(std::sqrt(d.circuit.components.size())));
    for (int i = 0; i < d.circuit.components.size(); ++i) {
        Component& c = d.circuit.components[i];
        c.footprint = c.symbol == QLatin1String("chip") ? QStringLiteral("SO-16") : QStringLiteral("0603");
        d.layout.placements.put({.id = idOf(random), .component = c.id,
                                 .place = {{(i % columns) * 12'000'000, (i / columns) * 12'000'000}, 90.0 * (i % 4), i % 5 == 0}});
    }
    settle(d);
    return d;
}

// Joins the pads of every net one after the other, on both layers, with `tracks` pieces or a few less in all.
inline void route(Design& d, int tracks) {
    QRandomGenerator random(3);
    const Parts parts(d);
    QHash<QUuid, std::vector<Point>> pads;
    qsizetype joints = 0;
    for (const Placement* p : d.layout.placements.sorted()) {
        for (const PlacedPad& pad : parts.pads(*p)) {
            if (!pad.net.isNull()) {
                auto& list = pads[pad.net];
                joints += !list.empty();
                list.push_back(pad.pad.at);
            }
        }
    }
    const int pieces = qMax(1, static_cast<int>((tracks - 2 * joints) / qMax<qsizetype>(1, joints)));
    for (const Net& net : std::as_const(d.circuit.nets)) {
        const auto& at = pads[net.id];
        for (std::size_t i = 0; i < at.size(); ++i) { // a via beside every pad, so that the side does not matter
            const Point via = at[i] + Point{0, 1'000'000};
            d.layout.vias.put({.id = idOf(random), .net = net.id, .at = via});
            if (i == 0) {
                continue;
            }
            const Point from = at[i - 1] + Point{0, 1'000'000}, way = via - from;
            const Layer layer{LayerKind::Copper, random.bounded(2) == 1};
            Point last = from;
            for (int k = 1; k <= pieces; ++k) {
                const Point next = k == pieces ? via : from + Point{way.x * k / pieces, way.y * k / pieces};
                d.layout.tracks.put({.id = idOf(random), .net = net.id, .layer = layer, .from = last, .to = next});
                last = next;
            }
        }
        for (const Point p : at) {
            for (const bool bottom : {false, true}) {
                d.layout.tracks.put({.id = idOf(random), .net = net.id, .layer = {LayerKind::Copper, bottom}, .from = p, .to = p + Point{0, 1'000'000}});
            }
        }
    }
}

} // namespace bl::bench
