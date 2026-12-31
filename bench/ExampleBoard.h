#pragma once

// A small board that is laid out as one would: for demos, and for tests that need copper which keeps its distances.

#include "bench/LayoutFixture.h"
#include "board/Check.h"

namespace bl::bench {

// A chip with six parts to each seven, some of them with pins through the board, tracks that keep their distance, and a few vias of
// the ground.
inline Design exampleBoard(int count = 28) {
    constexpr Length mm = planar::kPerMm;
    Design d = boardOf(count);
    dress(d);
    d.layout.areas = {};
    d.layout.keepOuts = {};
    Footprint pins;
    pins.name = QStringLiteral("header-2");
    for (const int i : {0, 1}) {
        pins.pads << Pad{.number = QString::number(i + 1), .shape = i == 0 ? PadShape::Rectangle : PadShape::Circle,
                         .at = {i == 0 ? -1'270'000 : 1'270'000, 0}, .size = {1'700'000, 1'700'000}, .hole = Hole{1'000'000, 1'000'000}};
    }
    d.keep(pins);
    QUuid ground;
    for (const Net& net : std::as_const(d.circuit.nets)) {
        ground = net.name == QLatin1String("GND") ? net.id : ground;
    }
    int number = 0;
    for (Component& c : d.circuit.components) {
        if (c.footprint == QLatin1String("0603") && ++number % 4 == 2) c.footprint = pins.name;
    }
    takeAll(d);
    QRandomGenerator random(5);
    Check check;
    check.follow(d);
    const auto put = [&](const QUuid& net, Layer layer, std::initializer_list<Point> way) {
        QList<Track> tracks;
        for (auto p = way.begin(); p + 1 != way.end(); ++p) {
            if (*p == p[1]) continue;
            tracks << Track{.id = idOf(random), .net = net, .layer = layer, .width = 250'000, .from = *p, .to = p[1]};
            if (!check.of(tracks.last()).empty()) return false;
        }
        for (const Track& t : tracks) d.layout.tracks.put(t);
        check.follow(d);
        return true;
    };
    const Parts parts(d);
    QHash<QUuid, std::vector<PlacedPad>> pads;
    for (const Placement* p : d.layout.placements.sorted()) {
        for (const PlacedPad& pad : parts.pads(*p)) pads[pad.net].push_back(pad);
    }
    for (const Net& net : std::as_const(d.circuit.nets)) {
        const auto& of = pads[net.id];
        if (net.name == QLatin1String("GND") || net.name == QLatin1String("+3V3")) continue;
        for (std::size_t i = 1; i < of.size(); ++i) {
            const Point a = of[i - 1].pad.at, b = of[i].pad.at, way = b - a;
            const Length x = std::abs(way.x), y = std::abs(way.y), both = std::min(x, y);
            const Point slant{way.x < 0 ? -both : both, way.y < 0 ? -both : both};
            for (const Layer layer : {Layer{}, Layer{LayerKind::Copper, true}}) {
                const auto on = [&](const PlacedPad& pad) { return pad.pad.hole || pad.pad.bottom == layer.bottom; };
                if (on(of[i - 1]) && on(of[i]) &&
                    (put(net.id, layer, {a, a + slant, b}) || put(net.id, layer, {a, b - slant, b}) ||
                     put(net.id, layer, {a, {b.x, a.y}, b}))) {
                    break;
                }
            }
        }
    }
    planar::Bounds all;
    for (const Placement& p : d.layout.placements) all.add(p.place.at);
    for (Length y = all.low.y - 6 * mm; y <= all.high.y + 6 * mm; y += 12 * mm) {
        for (Length x = all.low.x - 6 * mm; x <= all.high.x + 6 * mm; x += 12 * mm) {
            const Via via{.id = idOf(random), .net = ground, .at = {x, y}};
            if (check.of(via).empty()) d.layout.vias.put(via);
        }
    }
    return d;
}

} // namespace bl::bench
