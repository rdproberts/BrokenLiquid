#pragma once

// Boards to pick things on, in the circuit, the layout and in 3D.

#include "bench/SolidFixture.h"
#include "board/PageEdit.h"

namespace bl::bench {

// Two pages and a block that is used twice, all of resistors, and a layout of them:
//   page "Input": R1 and R2 are joined by SIGNAL. R3 is not on the board yet. Boxes "Left" and "Right", each of the block "Half".
//   page "Half": R4 and R5 are joined by MIDDLE.
//   page "Output": R6 is on SIGNAL too. R7, on the underside of the board, is joined to R6.
inline Design chosenBoard(int tracks = 60) {
    needFonts();
    QRandomGenerator ids(21);
    Design d = newDesign({}, drawing::DraftingStandard::Iso);
    const electrical::Symbol& r = *electrical::standardSymbols().find(QStringLiteral("resistor"));
    d.keep(r);
    d.keep(twoPads());
    d.keep(sixteenPads());
    const auto pins = d.symbols->pins(r.name, 1);
    const auto on = [](int column, int row) { return Point{column * electrical::kGrid, row * electrical::kGrid}; };
    Circuit& c = d.circuit;
    const Block half{idOf(ids), QStringLiteral("Half")};
    c.blocks = {half};
    c.pages.front().name = QStringLiteral("Input");
    const auto page = [&](const char* name) {
        Page p = c.pages.front();
        p.id = idOf(ids), p.name = QString::fromLatin1(name);
        p.symbols.clear(), p.lines.clear(), p.labels.clear(), p.uses.clear();
        return p;
    };
    Page inside = page("Half"), output = page("Output");
    inside.block = half.id;
    Page& input = c.pages.front();
    const auto part = [&](Page& p, int number, int column, int row) {
        c.components.append({.id = idOf(ids), .reference = QStringLiteral("R%1").arg(number), .value = number % 2 ? QStringLiteral("10k") : QStringLiteral("470R"),
                             .symbol = r.name, .footprint = QStringLiteral("0603")});
        p.symbols.append({idOf(ids), c.components.last().id, 1, {on(column, row)}});
    };
    const auto join = [&](Page& p, int a, int b) { p.lines.append({idOf(ids), p.symbols[a].pose.apply(pins.back().at), p.symbols[b].pose.apply(pins.front().at)}); };
    const auto name = [&](Page& p, Point at, const char* text) { p.labels.append({.id = idOf(ids), .at = at, .text = QString::fromLatin1(text)}); };
    part(input, 1, 16, 50), part(input, 2, 32, 50), part(input, 3, 48, 50);
    join(input, 0, 1);
    name(input, on(24, 50), "SIGNAL");
    for (const auto& [text, column] : {std::pair("Left", 16), std::pair("Right", 40)}) {
        input.uses.append({.id = idOf(ids), .block = half.id, .name = QString::fromLatin1(text), .at = on(column, 30), .size = on(14, 8)});
    }
    part(inside, 4, 20, 40), part(inside, 5, 36, 40);
    join(inside, 0, 1);
    name(inside, on(28, 40), "MIDDLE");
    part(output, 6, 20, 40), part(output, 7, 36, 40);
    join(output, 0, 1);
    output.lines.append({idOf(ids), on(14, 40), output.symbols[0].pose.apply(pins.front().at)});
    name(output, on(14, 40), "SIGNAL");
    c.pages << inside << output;
    settle(d);

    givePackage(d, QStringLiteral("0603"), QStringLiteral("Resistor"), resistor0603());
    int number = 0;
    for (const PartUse& use : usesOf(c)) {
        const QString& called = use.component->reference;
        if (called == QLatin1String("R3")) {
            continue;
        }
        d.layout.placements.put({.id = idOf(ids), .path = use.path, .component = use.component->id,
                                 .place = {{(number % 4) * 12 * planar::kPerMm, (number / 4) * 12 * planar::kPerMm}, number % 3 ? 0.0 : 90.0, called == QLatin1String("R7")}});
        ++number;
    }
    settle(d);
    takeAll(d);
    route(d, tracks);
    dress(d);
    settle(d);
    return d;
}

// Resistors with one end each on the same net, in rows of 25 on one page and on the board.
inline Design sharedNet(int parts = 500) {
    needFonts();
    QRandomGenerator ids(22);
    Design d = newDesign({}, drawing::DraftingStandard::Iso);
    const electrical::Symbol& r = *electrical::standardSymbols().find(QStringLiteral("resistor"));
    d.keep(r);
    d.keep(twoPads());
    d.keep(sixteenPads());
    const Point end = d.symbols->pins(r.name, 1).front().at;
    Page& page = d.circuit.pages.front();
    for (int i = 0; i < parts; ++i) {
        const int column = i % 25, row = i / 25;
        d.circuit.components.append({.id = idOf(ids), .reference = QStringLiteral("R%1").arg(i + 1), .symbol = r.name, .footprint = QStringLiteral("0603")});
        page.symbols.append({idOf(ids), d.circuit.components.last().id, 1, {Point{(10 + 4 * column) * electrical::kGrid, (12 + 8 * row) * electrical::kGrid}, 1}});
        const Point at = page.symbols.last().pose.apply(end);
        if (column == 0) {
            page.labels.append({.id = idOf(ids), .at = at, .text = QStringLiteral("SHARED")});
        } else {
            page.lines.append({idOf(ids), page.symbols[i - 1].pose.apply(end), at});
        }
        d.layout.placements.put({.id = idOf(ids), .component = d.circuit.components.last().id, .place = {{column * 6 * planar::kPerMm, row * 6 * planar::kPerMm}, 0.0, i % 5 == 0}});
    }
    settle(d);
    takeAll(d);
    route(d, 4 * parts);
    dress(d);
    settle(d);
    return d;
}

inline const Component& partCalled(const Design& d, const char* reference) {
    return *std::ranges::find(d.circuit.components, QLatin1String(reference), &Component::reference);
}
inline QUuid netCalled(const Design& d, const char* name) { // the first of the name: the block has one for each use
    const auto net = std::ranges::find_if(d.circuit.nets, [&](const Net& n) { return n.name == QLatin1String(name) || n.name.endsWith(QLatin1Char('/') + QLatin1String(name)); });
    return net == d.circuit.nets.end() ? QUuid() : net->id;
}

} // namespace bl::bench
