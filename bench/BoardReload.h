#pragma once

#include "bench/BoardRead.h"
#include "board/BoardImport.h"
#include "doc/BoardShape.h"
#include <QFile>
#include "doc/Rebuild.h"

namespace bl::bench {

class LinkedBoard {
public:
    explicit LinkedBoard(const QString& path) {
        auto text = QByteArray::fromStdString(boardText(500));
        const auto write = [&] {
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size())
                throw std::runtime_error(file.errorString().toStdString());
        };
        write();
        feature = board::applyBoard(part, board::fromFile(path));
        text.replace("(at 149 100)", "(at 150 100)");
        write();
    }

    void reload() {
        auto after = board::previewReload(part.model(), feature, {}, [&](int done, int count) {
            if (done > 0 && done < count) progress = true;
        });
        board::applyBoard(part, after, feature);
    }

    bool correct() const {
        const auto& model = part.model();
        return progress && model.bodies.size() == 501 &&
               board::messages(*model.feature(feature)->board) == QStringList{"R500 moved 1 mm"} &&
               std::abs(model.bodies.back().shape.Location().Transformation().TranslationPart().X() - 150) < 1e-6;
    }

private:
    doc::Document part{doc::DocumentType::Part, "Panel"};
    QUuid feature;
    bool progress = false;
};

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
