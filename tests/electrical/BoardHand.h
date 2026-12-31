#pragma once

// Boards put together by hand for tests: a rectangle, and parts on it one after another.

#include "bench/Fonts.h"
#include "bench/SolidFixture.h"
#include "board/SolidBoard.h"
#include "kernel/Import.h"
#include "doc/PartExchange.h"

#include <QFile>
#include <QTemporaryDir>

#include <gtest/gtest.h>

namespace bl::board::byhand {

inline constexpr Length mm = planar::kPerMm;

inline Point at(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }

inline QByteArray stepOf(const TopoDS_Shape& shape) {
    QTemporaryDir folder;
    const QString path = folder.filePath("model.step");
    EXPECT_TRUE(kernel::exportStep(shape, path.toStdWString()));
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

// A rectangle with one part after another put on it by hand.
struct Hand {
    Design d;

    Hand(double width = 60, double height = 40) {
        const Point corners[]{{0, 0}, at(width, 0), at(width, height), at(0, height)};
        for (int i = 0; i < 4; ++i) {
            d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Outline}, PrintLine{corners[i], corners[(i + 1) % 4], 100'000}}});
        }
        followForm(d);
    }
    Component& add(const QString& reference, const Footprint& footprint, Place place, const FootprintChoice& choice = {}) {
        d.keep(footprint);
        Component c{.id = QUuid::createUuid(), .reference = reference, .footprint = footprint.name};
        if (choice.package || !choice.model.isEmpty()) {
            c.part = footprint.name + " part";
            LibraryPart part{.name = c.part, .footprints = {choice}};
            part.footprints.front().footprint = footprint.name;
            d.parts.insert(c.part, std::make_shared<const LibraryPart>(part));
        }
        d.circuit.components.append(c);
        d.layout.placements.put({.id = QUuid::createUuid(), .component = c.id, .place = place});
        return d.circuit.components.back();
    }
    Component& add(const QString& reference, const Package& package, Place place) { return add(reference, footprintOf(package), place, {.package = package}); }
    void move(const Component& c, Place place) {
        for (const Placement* p : d.layout.placements.sorted()) {
            if (p->component == c.id) {
                d.layout.placements.edit(p->id, [&](Placement& moved) { moved.place = place; });
                return;
            }
        }
    }
};

inline Footprint drilled(const QString& name, std::vector<Pad> pads) {
    Footprint f;
    f.name = name;
    int number = 0;
    for (Pad& pad : pads) {
        if (pad.number.isEmpty()) {
            pad.number = QString::number(++number);
        }
        f.pads << pad;
    }
    return f;
}
inline Pad hole(double x, double y, double across, bool plated = true) {
    return {.shape = PadShape::Circle, .at = at(x, y), .size = at(across + 1, across + 1), .hole = Hole{planar::fromMm(across), planar::fromMm(across), plated}};
}

} // namespace bl::board::byhand
