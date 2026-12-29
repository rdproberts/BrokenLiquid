#pragma once

#include "assembly/Interference.h"

#include <BRepPrimAPI_MakeBox.hxx>

namespace bl::bench {

inline assembly::AssemblyModel clearanceRow() {
    auto part = std::make_shared<doc::PartModel>();
    part->bodies.emplace_back().shape = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    assembly::AssemblyModel model;
    for (int i = 0; i < 100; ++i) {
        auto& c = model.components.emplace_back();
        c.part = part;
        c.placement.position = gp_XYZ(i * 10.25, 0, 0);
    }
    return model;
}

inline bool gapsCorrect(const assembly::InterferenceResult& result) {
    if (result.failed || result.cancelled || result.pairs != 99 || result.found.size() != 99) return false;
    for (size_t i = 0; i < result.found.size(); ++i) {
        const auto& gap = result.found[i].gap;
        if (!gap || std::abs(gap->distance - 0.25) > 1e-7 || std::abs(gap->first.X() - (i * 10.25 + 10)) > 1e-7 ||
            std::abs(gap->second.X() - (i + 1) * 10.25) > 1e-7) return false;
    }
    return true;
}

} // namespace bl::bench
