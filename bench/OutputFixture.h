#pragma once

// A circuit of many pages whose signals go on from one to the next, for writing it to files.

#include "bench/NetFixture.h"
#include "board/PageOutput.h"
#include "board/PartsTable.h"

namespace bl::bench {

// Each page has four bus chips on one bus, six resistors with values, a gate of a chip that has others elsewhere, and names: the bus
// for all pages, one for this page and the next, one for this page alone. The parts list is on pages at the end.
inline Design pagesDesign(int count) {
    NetPage n;
    const electrical::Symbol& gates = *electrical::standardSymbols().find(QStringLiteral("gate-nand-quad"));
    n.design.keep(gates);
    QUuid chip;
    for (int page = 0; page < count; ++page) {
        if (page > 0) {
            n.next(QStringLiteral("Page %1").arg(page + 1));
        }
        for (int i = 0; i < 4; ++i) {
            const QString name = QStringLiteral("U%1").arg(page * 4 + i + 1);
            const QUuid symbol = n.part(QStringLiteral("bus-chip"), name, on(40 + 30 * i, 80), 0, QStringLiteral("Memory"));
            if (i == 0) {
                n.bus({on(28, 70), on(28, 90)});
                n.label(QStringLiteral("D[0..7]"), on(28, 90));
                settle(n.design);
                joinBus(n.design, {.page = n.id(), .bus = n.busLine(), .symbol = symbol, .start = QStringLiteral("1")});
            }
            for (int k = 0; k < 8; ++k) {
                const Point pin = on(45 + 30 * i, 87 - 2 * k), end = pin + on(3, 0);
                n.wire({pin, end});
                n.label(k == 0   ? QStringLiteral("LINK_%1").arg(page / 2)
                        : k == 1 ? QStringLiteral("SDA")
                        : k == 2 ? QStringLiteral("CLK")
                                 : QStringLiteral("A%1_%2").arg(page).arg(8 * i + k),
                        end, k == 2);
            }
        }
        for (int i = 0; i < 6; ++i) {
            n.part(QStringLiteral("resistor"), QStringLiteral("R%1").arg(page * 6 + i + 1), on(30 + 16 * i, 50), 0, QStringLiteral("4k7"));
        }
        const int unit = page % 4 + 1;
        if (unit == 1) {
            const Component c{.id = chip = QUuid::createUuid(), .reference = QStringLiteral("U%1").arg(1000 + page / 4), .symbol = gates.name};
            n.design.circuit.components.append(c);
        }
        n.page().symbols.append({QUuid::createUuid(), chip, unit, {on(60, 30)}});
    }
    settle(n.design);
    addTablePages(n.design);
    return std::move(n.design);
}

} // namespace bl::bench
