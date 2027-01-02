#pragma once

// Boards with bodies on them, for tests, benchmarks and pictures: those of LayoutFixture.h whose parts have packages.

#include "bench/Fonts.h"
#include "bench/LayoutFixture.h"
#include "bench/PackageFixture.h"
#include "board/Component.h"
#include "board/Form.h"
#include "board/SolidBoard.h"
#include "board/Taken.h"
#include "doc/PartModel.h"

namespace bl::bench {

// Gives the components that have this footprint the part `name` with a package, and the footprint that goes with it.
inline void givePackage(Design& d, const QString& footprint, const QString& name, const Package& package) {
    Footprint made = footprintOf(package);
    made.name = footprint;
    d.keep(std::move(made));
    d.parts.insert(name, std::make_shared<const LibraryPart>(LibraryPart{.name = name, .footprints = {{.footprint = footprint, .package = package}}}));
    for (Component& c : d.circuit.components) {
        if (c.footprint == footprint) {
            c.part = name;
        }
    }
}

// `parts` in rows on a finished board, one in five below it. With `tracks` it is routed, with about as many pieces.
inline Design solidBoard(int parts, int tracks = 0) {
    needFonts(); // names are printed on it
    Design d = boardOf(parts);
    givePackage(d, QStringLiteral("0603"), QStringLiteral("Resistor"), resistor0603());
    givePackage(d, QStringLiteral("SO-16"), QStringLiteral("Driver"), soic16());
    settle(d);
    takeAll(d);
    if (tracks > 0) {
        route(d, tracks);
    }
    dress(d);
    settle(d);
    return d;
}

// circuitOf completes the last row of seven. Leave the extra parts off the board for the STEP count.
inline Design stepBoard500() {
    auto design = solidBoard(500);
    const auto rows = design.layout.placements.sorted();
    std::vector<QUuid> extra;
    for (std::size_t i = 500; i < rows.size(); ++i) extra.push_back(rows[i]->id);
    for (const auto& id : extra) design.layout.placements.remove(id);
    return design;
}

// Such a board in three dimensions, and one part of it moved.
struct SolidMove {
    Design design;
    SolidBoard solid;
    std::shared_ptr<const doc::PartModel> before;
    QUuid moved; // the body

    SolidMove(int parts, int tracks) : design(solidBoard(parts, tracks)) {
        solid.follow(design);
        solid.part()->prints.front().print->layers();
        before = solid.part();
    }
    void moveOne() { // there and back
        const Placement placed = *design.layout.placements.sorted()[7]; // on the top
        moved = doc::boardPartId(solidFeature(), solidKey(placed.path, placed.component));
        design.layout.placements.edit(placed.id, [&](Placement& p) { p.place.at.x += (m_away ? -1 : 1) * 2 * planar::kPerMm; });
        m_away = !m_away;
        before = solid.part();
        solid.follow(design);
    }
    void addTrack() {
        const Net& net = design.circuit.nets.front();
        const Point at{30 * planar::kPerMm + m_added++ * 100'000, 6 * planar::kPerMm};
        design.layout.tracks.put({.id = QUuid::createUuid(), .net = net.id, .layer = {LayerKind::Copper}, .from = at, .to = at + Point{0, 3 * planar::kPerMm}});
        before = solid.part();
        solid.follow(design);
    }
    // All bodies but the moved one are the same as before, and that one has the same shape elsewhere.
    bool onlyOneMoved() const {
        const auto &now = solid.part()->bodies, &then = before->bodies;
        bool right = now.size() == then.size() && now.size() > 1;
        for (std::size_t i = 0; right && i < now.size(); ++i) {
            const bool isMoved = now[i].id == moved;
            right = now[i].shape.IsPartner(then[i].shape) && now[i].shape.IsSame(then[i].shape) != isMoved;
        }
        return right;
    }

private:
    bool m_away = false;
    int m_added = 0;
};
inline std::size_t trianglesOf(const doc::PartModel& board) { // of its copper, mask and print
    std::size_t count = 0;
    for (const doc::PrintLayer& layer : board.prints.front().print->layers()) {
        count += layer.shape.triangles.size() / 3;
    }
    return count;
}

} // namespace bl::bench
