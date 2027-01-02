#pragma once

#include "bench/SolidFixture.h"
#include "board/Filling.h"

namespace bl::bench {

// Four layers with an area on each, filled, and about 5,000 pieces of track.
inline Design factoryBoard() {
    Design d = solidBoard(500, 5'000);
    d.layout.stack = stackOf(4);
    QRandomGenerator random(181);
    CopperArea area = *d.layout.areas.sorted().front();
    for (const Layer layer : {Layer{}, Layer{LayerKind::Copper, false, 1}, Layer{LayerKind::Copper, false, 2}}) {
        area.id = idOf(random);
        area.layer = layer;
        d.layout.areas.put(area);
    }
    board::takeAll(d);
    board::fillAll(d);
    return d;
}

} // namespace bl::bench
