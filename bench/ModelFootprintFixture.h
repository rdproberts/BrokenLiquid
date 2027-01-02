#pragma once

#include "bench/ConnectorFixture.h"
#include "board/ModelFootprint.h"

namespace bl::bench {

inline board::FootprintWork headerLands(const TopoDS_Shape& shape) {
    doc::PartModel part;
    part.bodies.emplace_back().shape = shape;
    const auto model = board::pinModelOf(part);
    for (const auto& bank : model.banks) {
        if (bank.ends.size() != 40 || model.ends[bank.ends.front()].out.Z() < 0.99)
            continue;
        QList<board::PickedEnd> contacts;
        for (int i = 0; i < bank.ends.size(); ++i)
            contacts.append({bank.ends[i], bank.numbers[i]});
        return board::fitModel(board::FootprintEdit("Two rows").work(), model, contacts, true);
    }
    return {};
}

inline bool headerFits(const board::FootprintWork& work) {
    if (work.drawing.pads.size() != 40)
        return false;
    const auto report = board::checkSeat(work.drawing);
    return report.problems.empty() && report.spaces.size() == 40 &&
           work.drawing.pads.first().hole.has_value();
}

} // namespace bl::bench
