#pragma once

#include "doc/BoardShape.h"
#include "doc/Rebuild.h"

namespace bl::bench {

// A 25 by 20 array of identical packages. Move one without changing the others.
inline doc::PartModel boardArray() {
    constexpr auto mm = planar::kPerMm;
    auto data = std::make_shared<doc::BoardShape>();
    data->thickness = 1'600'000;
    data->outline = {{"1", {}, {150 * mm, 0}}, {"2", {150 * mm, 0}, {150 * mm, 120 * mm}},
                     {"3", {150 * mm, 120 * mm}, {0, 120 * mm}}, {"4", {0, 120 * mm}, {}}};
    for (int i = 0; i < 500; ++i) {
        auto& p = data->placements.emplace_back();
        p.reference = "U" + std::to_string(i + 1);
        p.at = {(3 + 6 * (i % 25)) * mm, (3 + 6 * (i / 25)) * mm};
        p.low = {-mm, -mm};
        p.high = {mm, mm};
        p.height = mm;
    }
    doc::PartModel part;
    auto& f = part.features.emplace_back();
    f.type = doc::FeatureType::Board;
    f.name = QStringLiteral("Board1");
    f.board = data;
    return part;
}

inline void buildAndMove(doc::PartModel& model) {
    doc::rebuild(model);
    const auto before = model;
    auto data = std::make_shared<doc::BoardShape>(*model.features.front().board);
    data->placements.back().at.x += planar::kPerMm;
    model.features.front().board = data;
    doc::rebuild(model, &before);
}

inline bool boardMoved(const doc::PartModel& model) {
    return model.bodies.size() == 501 && model.bodies[1].shape.IsPartner(model.bodies.back().shape) &&
           std::abs(model.bodies.back().shape.Location().Transformation().TranslationPart().X() - 148) < 1e-6;
}

} // namespace bl::bench
