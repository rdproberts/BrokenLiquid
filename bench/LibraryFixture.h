#pragma once

// Libraries of components for tests, benchmarks and pictures.

#include "bench/PackageFixture.h"
#include "board/Library.h"

#include <QDir>
#include <QFile>

#include <future>

namespace bl::bench {

// A component of one of the standard symbols in one package, with pins that fit.
inline WholePart partOf(const QString& name, const QString& symbol, const Package& package) {
    WholePart whole{.part = {.name = name, .symbol = symbol}};
    whole.symbol = std::make_shared<const electrical::Symbol>(*electrical::standardSymbols().find(symbol));
    const Footprint footprint = footprintOf(package);
    whole.part.footprints = {{.footprint = footprint.name, .package = package}};
    whole.footprints.insert(footprint.name, std::make_shared<const Footprint>(footprint));
    return whole;
}
inline WholePart resistorFamily() {
    WholePart whole = partOf(QStringLiteral("Resistor 0603 1%"), QStringLiteral("resistor"), resistor0603());
    whole.part.description = QStringLiteral("Thick film");
    whole.part.family = Quantity::Resistance;
    whole.part.fields = {{"Tolerance", "1%"}, {"Power", "0.1 W"}};
    whole.part.words = {"chip"};
    return whole;
}

// As people have them after some years: families of small parts, and chips by their makers' numbers. All of them name the same
// few symbols and footprints.
inline std::vector<LibraryPart> manyParts(int count) {
    std::vector<LibraryPart> all;
    const QStringList sizes{"0402", "0603", "0805", "1206", "2512"}, kinds{"Resistor", "Capacitor", "Inductor", "Ferrite bead", "LED"};
    const QStringList makers{"Northwind", "Contoso", "Fabrikam", "Tailspin"};
    for (int i = 0; i < count; ++i) {
        LibraryPart part{.symbol = "resistor", .footprints = {{.footprint = i % 4 ? sizes[i / 5 % 5] : QStringLiteral("SOIC-8")}}};
        if (i % 4 != 0) {
            const int kind = i % 5;
            part.name = QStringLiteral("%1 %2 %3").arg(kinds[kind], sizes[i / 5 % 5]).arg(i);
            part.family = kind == 0 ? Quantity::Resistance : kind == 1 ? Quantity::Capacitance : kind == 2 ? Quantity::Inductance : Quantity::None;
            part.fields = {{"Tolerance", i % 3 ? "1%" : "5%"}, {"Voltage", QStringLiteral("%1 V").arg(10 + i % 7 * 10)}};
        } else {
            part.name = QStringLiteral("NW%1-%2").arg(1000 + i * 7).arg(QChar('A' + i % 26));
            part.value = part.name;
            part.description = QStringLiteral("Operational amplifier, rail to rail, %1 MHz").arg(i % 90);
            part.words = {"opamp", "low noise"};
        }
        part.numbers = {{makers[i % 4], QStringLiteral("%1-X%2").arg(makers[i % 4].first(2).toUpper()).arg(i, 0, 36)}};
        all.push_back(std::move(part));
    }
    return all;
}
// Written without waiting for the disk: that is not what is timed.
inline void writeParts(const QString& folder, const std::vector<LibraryPart>& parts) {
    savePart(folder, resistorFamily());
    const QDir components(folder + QStringLiteral("/components"));
    std::vector<std::future<void>> writing;
    for (std::size_t from = 0; from < 4; ++from) {
        writing.push_back(std::async(std::launch::async, [&, from] {
            for (std::size_t i = from; i < parts.size(); i += 4) {
                QFile file(components.filePath(QStringLiteral("part-%1.json").arg(i)));
                if (file.open(QIODevice::WriteOnly)) {
                    file.write(fileOf(parts[i]));
                }
            }
        }));
    }
}

} // namespace bl::bench
