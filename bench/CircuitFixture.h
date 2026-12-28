#pragma once

// Circuits for tests and benchmarks: symbols with a few pins on the grid, and a board of any size made of them.

#include "board/Circuit.h"

#include <QRandomGenerator>

#include <map>

namespace bl::bench {

using namespace board;
using electrical::kGrid;
using planar::Point;

inline Point on(int column, int row) { return {column * kGrid, row * kGrid}; }

// "two": pins 1 and 2 on the left and right. "quad": four gates of three pins and a fifth unit for the supply.
// "chip": 16 pins, eight on each side.
class Symbols : public PinSource {
public:
    Symbols() {
        using enum electrical::PinKind;
        m_units["two"] = {{{"1", "", Passive, on(-1, 0)}, {"2", "", Passive, on(1, 0)}}};
        auto& quad = m_units["quad"];
        for (int i = 0; i < 4; ++i) {
            const auto number = [&](int n) { return QString::number(3 * i + n); };
            quad.push_back({{number(1), "A", Input, on(-2, 1)}, {number(2), "B", Input, on(-2, -1)}, {number(3), "Y", Output, on(2, 0)}});
        }
        quad.push_back({{"13", "VCC", PowerInput, on(0, 2)}, {"14", "GND", Ground, on(0, -2)}});
        auto& chip = m_units["chip"].emplace_back();
        for (int i = 0; i < 16; ++i) {
            chip.append({QString::number(i + 1), {}, Bidirectional, i < 8 ? on(-3, 7 - 2 * i) : on(3, 2 * i - 23)});
        }
    }
    std::span<const Pin> pins(const QString& symbol, int unit) const override {
        const auto it = m_units.find(symbol);
        if (it == m_units.end() || unit < 1 || unit > static_cast<int>(it->second.size())) {
            return {};
        }
        return it->second[unit - 1];
    }

private:
    std::map<QString, std::vector<QList<Pin>>> m_units;
};

inline QUuid idOf(QRandomGenerator& random) {
    quint32 parts[4];
    random.fillRange(parts);
    return QUuid(parts[0], quint16(parts[1]), quint16(parts[1] >> 16), uchar(parts[2]), uchar(parts[2] >> 8), uchar(parts[2] >> 16),
                 uchar(parts[2] >> 24), uchar(parts[3]), uchar(parts[3] >> 8), uchar(parts[3] >> 16), uchar(parts[3] >> 24));
}

// Rows of a chip with six two-pin parts beside it: wired to each other, named across pages, and to the supplies.
inline Circuit circuitOf(int parts) {
    QRandomGenerator random(1);
    Circuit circuit;
    Page* page = nullptr;
    int counts[2] = {};
    const auto place = [&](const char* symbol, Point at) {
        const bool chip = QLatin1String(symbol) == QLatin1String("chip");
        Component c{.id = idOf(random), .reference = (chip ? "U%1" : "R%1"), .value = "10k", .symbol = symbol};
        c.reference = c.reference.arg(++counts[chip]);
        page->symbols.append({idOf(random), c.id, 1, {at}});
        circuit.components.append(std::move(c));
    };
    const auto wire = [&](Point a, Point b) { page->lines.append({idOf(random), a, b}); };
    for (int i = 0; i * 7 < parts; ++i) {
        const int slot = i % 6; // chips on a page
        if (slot == 0) {
            page = &circuit.pages.emplaceBack(Page{.id = idOf(random), .name = QStringLiteral("Page %1").arg(i / 6 + 1)});
        }
        const int x = 20 + 40 * (slot % 3), y = 20 + 40 * (slot / 3);
        place("chip", on(x, y));
        for (int k = 0; k < 6; ++k) {
            const int row = y + 7 - 2 * k;
            place("two", on(x + 10, row));
            wire(on(x + 3, row), on(x + 9, row));   // from the chip to the part
            wire(on(x + 11, row), on(x + 14, row)); // and on to a rail
            if (k % 2 == 0) {
                page->labels.append({idOf(random), on(x + 14, row), QStringLiteral("S%1").arg((i + k) % 200)});
            } else {
                page->supplies.append({idOf(random), k == 1 ? "GND" : "+3V3", "supply", {on(x + 14, row)}});
            }
            wire(on(x - 3, row), on(x - 6 - k, row)); // from the other side to the next chip's
            page->labels.append({idOf(random), on(x - 6 - k, row), QStringLiteral("B%1").arg(8 * (i / 4) + k)});
        }
        wire(on(x - 6, y + 12), on(x + 12, y + 12)); // lines that only cross, and two that are joined
        wire(on(x + 6, y - 14), on(x + 6, y + 14));
        page->junctions.append({idOf(random), on(x + 6, y + 12)});
    }
    return circuit;
}

} // namespace bl::bench
