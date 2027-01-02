#pragma once

// A board with pin headers in a row whose nets have names, for tests, benchmarks and pictures: pin 3 of J2 is on the net J2_S3.

#include "bench/NetFixture.h"
#include "bench/SolidFixture.h"

namespace bl::bench {

struct ConnectorBoard {
    Design design;
    std::vector<QUuid> connectors; // their components, J1 first
    int pins = 0;

    explicit ConnectorBoard(int count, int pinsOfEach = 4) : pins(pinsOfEach) {
        NetPage page;
        QList<electrical::Pin> ends;
        for (int i = 0; i < pins; ++i) {
            ends.append({QString::number(i + 1), QStringLiteral("P%1").arg(i + 1), electrical::PinKind::Passive, on(-2, -2 * i), electrical::Side::Left, kGrid});
        }
        page.design.keep(boxOf("plug", "J", ends, on(-1, -2 * pins), on(2, 1)));
        const Package package = header(pins);
        Footprint footprint = footprintOf(package);
        footprint.name = QStringLiteral("Header");
        page.design.keep(footprint);
        page.design.parts.insert("Plug", std::make_shared<const LibraryPart>(LibraryPart{.name = "Plug", .footprints = {{.footprint = footprint.name, .package = package}}}));
        for (int i = 0; i < count; ++i) {
            const Point at = on(10 + 8 * (i % 10), 10 + (2 * pins + 4) * (i / 10));
            const QString reference = QStringLiteral("J%1").arg(i + 1);
            page.part("plug", reference, at);
            Component& c = page.design.circuit.components.last();
            c.footprint = footprint.name;
            c.part = QStringLiteral("Plug");
            connectors.push_back(c.id);
            for (int k = 0; k < pins; ++k) {
                page.label(reference + QStringLiteral("_S%1").arg(k + 1), at + ends[k].at);
            }
        }
        design = std::move(page.design);
        constexpr Length mm = planar::kPerMm;
        const Point high{(10 * std::min(count, 10) + 10) * mm, (20 * ((count + 9) / 10) + 10) * mm};
        const Point corners[]{{0, 0}, {high.x, 0}, high, {0, high.y}};
        for (int i = 0; i < 4; ++i) {
            design.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Outline}, PrintLine{corners[i], corners[(i + 1) % 4], 100'000}}});
        }
        for (int i = 0; i < count; ++i) {
            design.layout.placements.put({.id = QUuid::createUuid(), .component = connectors[static_cast<std::size_t>(i)],
                                          .place = {{(10 + 10 * (i % 10)) * mm, (15 + 20 * (i / 10)) * mm}}});
        }
        followForm(design);
        settle(design);
    }
    // The nets of two pins of a connector change places.
    void swap(int connector, int one, int other) {
        const QString a = QStringLiteral("J%1_S%2").arg(connector).arg(one), b = QStringLiteral("J%1_S%2").arg(connector).arg(other);
        for (Page& page : design.circuit.pages) {
            for (electrical::Label& label : page.labels) {
                label.text = label.text == a ? b : label.text == b ? a : label.text;
            }
        }
        settle(design);
    }
};

} // namespace bl::bench
