#pragma once

// Boards for tests of the files a factory makes them from: one with one of everything, and any number of them put together by chance.

#include "bench/Fonts.h"
#include "bench/SolidFixture.h"
#include "board/Filling.h"
#include "board/Form.h"
#include "board/Marks.h"
#include "board/Taken.h"

#include <array>
#include <random>

namespace bl::board::tests {

using bench::idOf;
inline constexpr Length um = 1000, mm = planar::kPerMm;
inline Point at(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }

// A board with anything a layout can have, put together by chance. It breaks rules, which is no business of the files.
struct Chance {
    std::mt19937 random;
    QRandomGenerator ids;
    Design d;
    double width = 0, height = 0;

    explicit Chance(unsigned seed) : random(seed), ids(seed + 1) { make(); }

    int whole(int low, int high) { return std::uniform_int_distribution(low, high)(random); }
    double between(double low, double high) { return std::uniform_real_distribution(low, high)(random); }
    bool may(double share) { return between(0, 1) < share; }
    Point place() { return at(between(2, width - 2), between(2, height - 2)); }
    double angle() { return may(0.4) ? 90.0 * whole(0, 3) : between(-180, 180); }
    QUuid net() { return may(0.15) ? QUuid() : d.circuit.nets[whole(0, 3)].id; }
    Layer copper() {
        const auto all = copperLayers(d.layout.stack);
        return all[whole(0, static_cast<int>(all.size()) - 1)];
    }

    Pad pad(int number) {
        Pad p{.number = may(0.9) ? QString::number(number) : QString(), .shape = static_cast<PadShape>(whole(0, 4))};
        p.at = at(between(-3, 3), between(-3, 3));
        p.size = at(between(0.3, 2.5), between(0.3, 2.5));
        p.angle = angle();
        p.corner = planar::fromMm(between(0, 1.5));
        if (p.shape == PadShape::Polygon) {
            p.outline = {at(-1, -0.7), at(1.2, -0.7), at(1.2, 0.2), at(0.1, 0.3), at(-0.6, 1.1)};
        } else if (may(0.35)) {
            const double w = planar::toMm(p.size.x), h = p.shape == PadShape::Circle ? w : planar::toMm(p.size.y);
            p.hole = Hole{planar::fromMm(w * between(0.3, 0.6)), planar::fromMm(h * between(0.3, 0.6)), may(0.8)};
            if (p.shape == PadShape::Circle) p.hole->height = p.hole->width;
        }
        p.bottom = !p.hole && may(0.1);
        p.hasMask = may(0.9), p.hasPaste = may(0.9);
        if (may(0.3)) p.mask = planar::fromMm(between(-0.1, 0.2));
        if (may(0.3)) p.paste = planar::fromMm(between(-0.12, 0.05));
        return p;
    }
    Print print(Layer layer, Point where) {
        switch (whole(0, 3)) {
        case 0: return {layer, PrintLine{where, where + at(between(-3, 3), between(-3, 3)), planar::fromMm(may(0.2) ? 0.0 : between(0.1, 0.5))}};
        case 1: return {layer, PrintArc{where, planar::fromMm(between(0.5, 3)), planar::fromMm(between(0.1, 0.4)), angle(), may(0.3) ? 360.0 : between(-330, 330)}};
        case 2: return {layer, PrintArea{{where, where + at(2, 0.3), where + at(1.4, 2), where + at(0.7, 0.8)}}};
        default: return {layer, PrintText{where, may(0.5) ? "R47 {name}" : "Test", planar::fromMm(between(0.8, 2)), planar::fromMm(0.15), angle(), kPen}};
        }
    }
    void make() {
        width = between(20, 40), height = between(20, 40);
        d.layout.stack = stackOf(std::array{1, 2, 2, 4}[static_cast<std::size_t>(whole(0, 3))]);
        d.layout.stack.openVias = may(0.3);
        if (may(0.5)) d.layout.origin = place();
        const Point corners[]{{}, at(width, 0), at(width, height), at(0, height)};
        for (int i = 0; i < 4; ++i) {
            d.layout.drawings.put({idOf(ids), {Layer{LayerKind::Outline}, PrintLine{corners[i], corners[(i + 1) % 4], 100 * um}}});
        }
        followForm(d);
        for (const char* name : {"GND", "VCC", "SDA", "Net/with, signs*"}) {
            d.circuit.nets.append(Net{.id = idOf(ids), .name = name, .given = true});
        }
        for (int i = whole(2, 6); i > 0; --i) {
            Footprint f;
            f.name = QStringLiteral("F%1").arg(i);
            const Component c{.id = idOf(ids), .reference = QStringLiteral("U%1").arg(i), .footprint = f.name};
            for (int k = whole(1, 5); k > 0; --k) {
                f.pads << pad(k);
                if (may(0.8)) d.circuit.nets[whole(0, 3)].pins.append({{}, c.id, QString::number(k)});
            }
            for (const LayerKind kind : {LayerKind::Copper, LayerKind::Mask, LayerKind::Paste, LayerKind::Silkscreen}) {
                if (may(0.3)) f.prints << print({kind, may(0.2)}, at(between(-4, 4), between(-4, 4)));
            }
            d.keep(f);
            d.circuit.components.append(c);
            d.layout.placements.put({.id = idOf(ids), .component = c.id, .place = {place(), angle(), may(0.4)}});
        }
        for (int i = whole(5, 25); i > 0; --i) {
            Track t{.id = idOf(ids), .net = net(), .layer = copper(), .width = planar::fromMm(between(0.1, 1)), .from = place(), .to = place()};
            if (may(0.3)) {
                t.over = place();
                const auto way = along(t); // the long way round through three places nearly in line leads off any board
                if (std::ranges::any_of(way, [](Point p) { return std::max(std::abs(p.x), std::abs(p.y)) > 200 * mm; })) t.over.reset();
            }
            d.layout.tracks.put(t);
        }
        for (int i = whole(0, 10); i > 0; --i) {
            const Length size = planar::fromMm(between(0.4, 1));
            d.layout.vias.put({.id = idOf(ids), .net = net(), .at = place(), .size = size, .hole = size / 2});
        }
        for (int i = whole(0, 2); i > 0; --i) {
            CopperArea a{.id = idOf(ids), .net = d.circuit.nets[whole(0, 3)].id, .layer = copper(), .order = i};
            const Point low = at(between(0, width / 2), between(0, height / 2)), high = at(between(width / 2, width), between(height / 2, height));
            a.outline = {low, {high.x, low.y}, high, {low.x, high.y}};
            a.smallestIsland = may(0.5) ? 1 * um : 0;
            d.layout.areas.put(a);
        }
        for (int i = whole(0, 4); i > 0; --i) {
            const auto kind = std::array{LayerKind::Copper, LayerKind::Mask, LayerKind::Paste, LayerKind::Silkscreen}[static_cast<std::size_t>(whole(0, 3))];
            d.layout.drawings.put({.id = idOf(ids), .print = print(kind == LayerKind::Copper ? copper() : Layer{kind, may(0.5)}, place())});
        }
        takeAll(d);
        fillAll(d);
    }
};

// --- a board with one of everything ----------------------------------------------------------------------

inline Design everything() {
    QRandomGenerator ids(181);
    Design d;
    d.layout.stack = stackOf(4);
    d.layout.stack.openVias = true;
    d.layout.origin = at(5, 5);
    d.drafting.title = {{"Title", "Everything"}, {"Revision", "B"}};
    const Layer edge{LayerKind::Outline}, silk{LayerKind::Silkscreen}, below{LayerKind::Silkscreen, true};
    const auto draw = [&](Print print) {
        const QUuid id = idOf(ids);
        d.layout.drawings.put({.id = id, .print = std::move(print)});
        return id;
    };
    // 40 x 30 with one round corner, a window, a round hole and a slot.
    draw({edge, PrintLine{at(0, 0), at(40, 0), 100 * um}});
    draw({edge, PrintLine{at(40, 0), at(40, 25), 100 * um}});
    draw({edge, PrintArc{at(35, 25), 5 * mm, 100 * um, 0, 90}});
    draw({edge, PrintLine{at(35, 30), at(0, 30), 100 * um}});
    draw({edge, PrintLine{at(0, 30), at(0, 0), 100 * um}});
    const Point window[]{at(30, 12), at(36, 12), at(36, 16), at(30, 16)};
    for (int i = 0; i < 4; ++i) draw({edge, PrintLine{window[i], window[(i + 1) % 4], 100 * um}});
    draw({edge, PrintArc{at(4, 26), 1'600 * um, 100 * um}});
    followForm(d);

    for (const char* name : {"GND", "VCC", "SDA"}) d.circuit.nets.append(Net{.id = idOf(ids), .name = name, .given = true});
    const auto net = [&](int i) { return d.circuit.nets[i].id; };
    const auto add = [&](const QString& reference, Footprint f, Place place, std::initializer_list<int> nets) {
        const Component c{.id = idOf(ids), .reference = reference, .value = "10k", .footprint = f.name};
        int k = 0;
        for (const int n : nets) d.circuit.nets[n].pins.append({{}, c.id, f.pads[k++].number});
        d.keep(std::move(f));
        d.circuit.components.append(c);
        d.layout.placements.put({.id = idOf(ids), .component = c.id, .place = place});
    };
    Footprint shapes{.name = "shapes"};
    shapes.pads = {{.number = "1", .shape = PadShape::Rectangle, .at = at(-4, 0), .size = at(1.2, 2)},
                   {.number = "2", .shape = PadShape::Rounded, .at = at(-2, 0), .size = at(1.2, 2), .corner = 300 * um},
                   {.number = "3", .shape = PadShape::Obround, .at = at(0, 0), .size = at(1, 2), .mask = -100 * um},
                   {.number = "4", .shape = PadShape::Circle, .at = at(2, 0), .size = at(1.5, 1.5), .paste = -150 * um},
                   {.number = "5", .shape = PadShape::Polygon, .at = at(4, 0), .outline = {at(-0.6, -1), at(0.6, -1), at(0.6, 0.4), at(0, 1), at(-0.6, 0.4)}}};
    shapes.prints = {{silk, PrintLine{at(-5, 1.3), at(5, 1.3), 150 * um}},
                     {silk, PrintText{at(0, 2.3), "{reference}", 1 * mm, 150 * um}},
                     {{LayerKind::Paste}, PrintArea{{at(-0.4, 1.4), at(0.4, 1.4), at(0.4, 1.8), at(-0.4, 1.8)}}}};
    add("U1", shapes, {at(10, 22), 0}, {0, 1, 2, 0, 1});
    add("U2", shapes, {at(22, 20), 33, true}, {0, 1, 2, 0});
    Footprint pins{.name = "pins"};
    pins.pads = {{.number = "A1", .shape = PadShape::Rectangle, .at = at(-2.54, 0), .size = at(1.8, 1.8), .hole = Hole{1 * mm, 1 * mm}},
                 {.number = "A2", .shape = PadShape::Circle, .at = at(0, 0), .size = at(1.8, 1.8), .hole = Hole{1 * mm, 1 * mm}},
                 {.number = "A3", .shape = PadShape::Obround, .at = at(2.54, 0), .size = at(1.4, 2.6), .hole = Hole{600 * um, 1'800 * um}},
                 {.shape = PadShape::Circle, .at = at(5.5, 0), .size = at(2, 2), .hole = Hole{2 * mm, 2 * mm, false}}};
    add("J1", pins, {at(10, 9), 15}, {0, 1, 2});

    const auto track = [&](int n, Layer layer, Point from, Point to, std::optional<Point> over = {}) {
        d.layout.tracks.put({.id = idOf(ids), .net = net(n), .layer = layer, .width = 250 * um, .from = from, .to = to, .over = over});
    };
    track(2, {}, at(10, 22), at(16, 16));
    track(2, {}, at(16, 16), at(20, 12), at(19, 15));
    track(1, {LayerKind::Copper, true}, at(20, 12), at(28, 12));
    track(1, {LayerKind::Copper, false, 1}, at(20, 5), at(28, 5));
    d.layout.vias.put({.id = idOf(ids), .net = net(2), .at = at(20, 12)});
    d.layout.vias.put({.id = idOf(ids), .net = net(1), .at = at(28, 5), .size = 800 * um, .hole = 400 * um});
    CopperArea ground{.id = idOf(ids), .net = net(0), .layer = {LayerKind::Copper, false, 2}, .fromEdge = 500 * um};
    d.layout.areas.put(ground);
    CopperArea top{.id = idOf(ids), .net = net(0), .outline = {at(1, 1), at(26, 1), at(26, 14), at(1, 14)}};
    d.layout.areas.put(top);

    draw({silk, PrintText{at(18, 27.8), "{name} {revision} {date}", 1'200 * um, 150 * um, 0, kPen}});
    draw({below, PrintText{at(30, 8), "BOTTOM", 1'500 * um, 200 * um, 0, kPen}});
    draw({silk, PrintArc{at(33, 21), 2 * mm, 150 * um, 30, 250}});
    draw({silk, PrintLine{at(36, 28), at(42, 22), 200 * um}}); // over the edge
    draw({{LayerKind::Copper}, PrintText{at(34, 9), "TOP", 1'500 * um, 250 * um, 0, kPen}});
    draw({{LayerKind::Mask}, PrintArea{{at(28, 18), at(31, 18), at(29.5, 20)}}});
    const QUuid cut = draw({{LayerKind::Copper}, PrintText{at(20, 3), "GND", 1'500 * um, 250 * um, 0, kPen}});
    d.layout.drawings.edit(cut, [](Drawing& drawing) { drawing.negative = true; });
    Drawing dot = alignmentDot(at(38, 20), 1 * mm, 1 * mm, false);
    dot.id = idOf(ids);
    d.layout.drawings.put(dot);
    takeAll(d);
    fillAll(d);
    return d;
}

} // namespace bl::board::tests
