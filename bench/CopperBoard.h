#pragma once

#include "bench/LayoutFixture.h"
#include "board/Check.h"
#include "board/Filling.h"
#include "planar/Pieces.h"

namespace bl::bench {

// Four layers and 500 parts: ground on both sides and on a layer of its own, the supply on the fourth and as a piece of the top.
struct CopperBoard {
    Design design = boardOf(500);
    QUuid ground, supply, piece, via; // two nets, the area of the supply on the top, and a via of the ground
    bool isMoved = false;

    CopperBoard() {
        design.layout.stack = stackOf(4);
        route(design, 1);
        dress(design);
        for (const Net& net : std::as_const(design.circuit.nets)) {
            if (net.name == QLatin1String("GND")) ground = net.id;
            if (net.name == QLatin1String("+3V3")) supply = net.id;
        }
        design.layout.areas = {};
        QRandomGenerator random(11);
        const auto area = [&](const QUuid& net, Layer layer) {
            const CopperArea a{.id = idOf(random), .net = net, .layer = layer, .fromEdge = 500'000};
            design.layout.areas.put(a);
            return a.id;
        };
        area(ground, {});
        area(ground, {LayerKind::Copper, false, 1});
        area(supply, {LayerKind::Copper, false, 2});
        area(ground, {LayerKind::Copper, true});
        piece = area(supply, {});
        design.layout.areas.edit(piece, [](CopperArea& a) {
            a.fromEdge.reset();
            a.outline = {{54'000'000, 54'000'000}, {126'000'000, 54'000'000}, {126'000'000, 90'000'000}, {54'000'000, 90'000'000}};
        });
        followForm(design);
        Check check; // the tracks of this board cross each other, so a place for a via is looked for
        check.follow(design);
        for (const Via* v : design.layout.vias.sorted()) {
            Via moved = *v;
            moved.at = moved.at + kMove;
            if (v->net == ground && check.of(*v).empty() && check.of(moved).empty()) via = v->id;
        }
    }

    static constexpr Point kMove{700'000, 300'000};
    // There and back again.
    void moveVia() {
        isMoved = !isMoved;
        design.layout.vias.edit(via, [this](Via& v) { v.at = isMoved ? v.at + kMove : v.at - kMove; });
    }
    bool isJoined() const { // to the ground on the bottom
        for (const CopperArea& area : design.layout.areas) {
            if (area.net == ground && area.layer.bottom) return design.fillings.value(area.id)->copper.contains(design.layout.vias.find(via)->at);
        }
        return false;
    }

    // What is wrong with the copper, or nothing: each area has some, and that covers vias of its net, those that tracks of
    // others leave free, and none of others.
    static QString wrong(const Design& design) {
        const auto& layout = design.layout;
        for (const CopperArea& area : layout.areas) {
            const auto filling = design.fillings.value(area.id);
            const QString name = QString::fromStdString(keyOf(area.layer));
            if (!filling || filling->from.isEmpty() || filling->copper.area() < 1e14) {
                return QStringLiteral("There is no copper on %1").arg(name);
            }
            const planar::Area inside = area.fromEdge ? planar::Area() : areaOf(area.outline);
            const planar::Pieces pieces(filling->copper);
            int own = 0, others = 0, count = 0;
            for (const Via* via : layout.vias.sorted()) {
                if ((!inside.empty() && !inside.contains(via->at)) || (via->net != area.net && ++count % 5 != 0)) continue;
                (via->net == area.net ? own : others) += (pieces.at(via->at) >= 0);
            }
            if (own == 0 || others != 0) return QStringLiteral("%1 covers %2 vias of its net and %3 of others").arg(name).arg(own).arg(others);
        }
        return {};
    }
};

} // namespace bl::bench
