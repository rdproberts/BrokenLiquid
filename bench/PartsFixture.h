#pragma once

// Circuits with many kinds of parts, for the tests and benchmarks of references and parts lists.

#include "board/PageEdit.h"

#include <algorithm>
#include <random>

namespace bl::bench {

// The same for the same seed: resistors, capacitors, transistors and chips of four gates on several pages, and a block that is
// used twice. Values are written in many ways, some parts are not fitted, some are locked, and some references are doubled or
// missing.
inline board::Design partsDesign(int count, unsigned seed) {
    using electrical::kGrid;
    std::mt19937 random(seed);
    const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    board::Design design = board::newDesign({}, drawing::DraftingStandard::Iso);
    const char* const kinds[] = {"resistor", "resistor", "capacitor", "capacitor", "transistor-npn", "gate-nand-quad"};
    for (const char* kind : kinds) {
        design.keep(*electrical::standardSymbols().find(QLatin1String(kind)));
    }
    const board::Block block{QUuid::createUuid(), QStringLiteral("Channel")};
    design.circuit.blocks.append(block);
    const int pages = 2 + count / 200;
    for (int i = 1; i < pages; ++i) {
        board::addPage(design, QStringLiteral("Page %1").arg(i + 1));
    }
    design.circuit.pages.back().block = block.id;
    for (int i = 0; i < 2; ++i) {
        design.circuit.pages.front().uses.append({QUuid::createUuid(), block.id, i ? QStringLiteral("Right") : QStringLiteral("Left"),
                                                  {(130 + 20 * i) * kGrid, 90 * kGrid}, {10 * kGrid, 8 * kGrid}, {}});
    }
    const QStringList resistances{"4k7", "4.7k", "4,7 kΩ", "4700", "10k", "10 k", "1M", "100", "0R", "10k 1%"};
    const QStringList capacitances{"100n", "0.1u", "0.1 µF", "0,1 μF", "10p", "4u7", "100n 16V", "100nF/16V", "DNP"};
    std::vector<int> used(static_cast<std::size_t>(pages));
    for (int i = 0; i < count; ++i) {
        const QString kind = QLatin1String(kinds[pick(6)]);
        const electrical::Symbol& symbol = *design.symbols->find(kind);
        board::Component c{.id = QUuid::createUuid(), .symbol = kind};
        const int number = pick(12);
        c.reference = number == 0 ? symbol.prefix + QLatin1Char('?') : number == 1 ? symbol.prefix + QStringLiteral("7") : symbol.prefix + QString::number(count + i);
        if (number == 2 && symbol.prefix == QLatin1String("R")) {
            c.reference = QStringLiteral("SHUNT%1").arg(QChar('A' + pick(26))); // a name of somebody's own
        }
        c.value = symbol.prefix == QLatin1String("R") ? resistances.at(pick(10)) : symbol.prefix == QLatin1String("C") ? capacitances.at(pick(9)) : QString();
        c.fresh = pick(3) == 0;
        c.locked = pick(9) == 0;
        c.doNotFit = pick(8) == 0;
        c.partNumber = pick(3) == 0 ? QStringLiteral("CT-%1").arg(pick(4)) : QString();
        if (pick(4) == 0) {
            c.fields.append({QStringLiteral("Tolerance"), pick(2) ? QStringLiteral("1%") : QStringLiteral("5%")});
        }
        if (pick(9) == 0) {
            c.alternatives = QList<board::MakerNumber>{{QStringLiteral("Fabrikam"), QStringLiteral("FK-%1").arg(pick(2))}};
        }
        const auto on = static_cast<std::size_t>(pick(pages));
        for (int unit = 1; unit <= symbol.units.size() && (unit == 1 || pick(4) > 0); ++unit) {
            const int at = used[on]++;
            design.circuit.pages[static_cast<qsizetype>(on)].symbols.append(
                {QUuid::createUuid(), c.id, unit, {{(12 + 8 * (at % 18)) * kGrid + pick(3) * kGrid, (100 - 8 * (at / 18 % 11)) * kGrid + pick(3) * kGrid}, pick(4), pick(2) == 1}});
        }
        design.circuit.components.append(std::move(c));
    }
    // Some of it is connected, and the parts are on the board.
    for (board::Page& page : design.circuit.pages) {
        const board::Page there = page;
        for (qsizetype i = 1; i < there.symbols.size(); i += 2) {
            const auto one = board::pinsIn(design)(there.symbols.at(i - 1)), two = board::pinsIn(design)(there.symbols.at(i));
            const planar::Point from = there.symbols.at(i - 1).pose.apply(one.back().at), to = there.symbols.at(i).pose.apply(two.front().at);
            page.lines.append({QUuid::createUuid(), from, {to.x, from.y}});
            page.lines.append({QUuid::createUuid(), {to.x, from.y}, to});
        }
    }
    int number = 0;
    for (const board::PartUse& use : board::usesOf(design.circuit)) {
        board::Placement placed{.id = QUuid::createUuid(), .component = use.component->id};
        placed.path = use.path;
        placed.place.at = {(number % 40) * planar::kPerMm, (number / 40) * planar::kPerMm};
        placed.locked = number++ % 5 == 0;
        design.layout.placements.put(placed);
    }
    board::settle(design);
    return design;
}

} // namespace bl::bench
