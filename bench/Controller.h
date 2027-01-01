#pragma once

#include "bench/BoardHousing.h"
#include "board/BoardExchange.h"
#include "sketch/Dxf.h"
#include "sketch/Geometry.h"

#include <QFile>

namespace bl::bench {

// The mechanical interface of the trial controller in tests/acceptance/controller.py.
// The two plates of BoardHousing stand in for the floor and roof of the case.
inline QByteArray controllerText(bool revised) {
    QByteArray data = R"((board_pcb (version 20240108) (general (thickness 1.6))
(gr_rect (start 0 0) (end 60 40) (layer Edge.Cuts))
(footprint MountingHole (layer F.Cu) (at 6 6) (property Reference H1)
 (pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu")))
(footprint MountingHole (layer F.Cu) (at 54 34) (property Reference H2)
 (pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu")))
(footprint Socket (layer F.Cu) (at 14 18) (property Reference J1)
 (pad 1 smd rect (at 0 0) (size 8 5) (layers F.Cu)))
(footprint Header (layer F.Cu) (at 46 20) (property Reference J2)
 (pad 1 smd rect (at 0 0) (size 6 4) (layers F.Cu)))
(footprint Controller (layer F.Cu) (at 32 25) (property Reference U1)
 (pad 1 smd rect (at 0 0) (size 7 7) (layers F.Cu)))
)";
    if (revised) {
        data.replace("60 40", "62 40").replace("14 18", "18 18");
        data += R"((footprint MountingHole (layer F.Cu) (at 45 6) (property Reference H3)
 (pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu"))))";
    } else {
        data += R"((footprint Chip (layer F.Cu) (at 32 10) (property Reference R1)
 (pad 1 smd rect (at 0 0) (size 3 1) (layers F.Cu))))";
    }
    return data + ')';
}

inline bool fitController(const QString& path) {
    auto write = [&](bool second) {
        const auto data = controllerText(second);
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    if (!write(false))
        return false;
    doc::BoardOptions options;
    options.heights = {{"Header", 10'000'000}, {"Socket", 11'000'000}, {"Chip", 1'000'000}};
    BoardHousing model(board::fromFile(path, options));
    auto fit = std::make_shared<doc::BoardFit>(*model.holes.boardFit);
    fit->places.emplace_back().label = "J2";
    fit->clearance = 0.5;
    model.holes.boardFit = fit;
    model.build();
    const auto fits = [&](double x) {
        const auto* cuts = model.result().feature(model.holes.id);
        const auto* posts = model.result().feature(model.bosses.id);
        return cuts && posts && cuts->state == doc::FeatureState::Ok &&
               posts->state == doc::FeatureState::Ok && cuts->boardFit->places.size() == 2 &&
               posts->boardFit->places.size() == 2 && std::abs(cuts->boardFit->places[0].at[0] - x) < .001 &&
               std::abs(cuts->boardFit->places[1].at[0] - 46) < .001;
    };
    if (!fits(14) || !write(true))
        return false;
    auto revision = board::previewReload(model.card.model(), model.board, {&model.assembly});
    board::applyBoard(model.card, revision, model.board);
    model.assembly.components.front().part = std::make_shared<doc::PartModel>(model.card.model());
    assembly::refreshReferences(model.assembly);
    if (!fits(18) || revision->holes.size() != 3 || revision->placements.size() != 3)
        return false;
    sketch::Sketch proof;
    const auto read = sketch::addDxf(proof, board::outlineDxf(*revision).toStdString());
    double right = 0;
    for (const auto& c : proof.curves())
        if (c.type == sketch::CurveType::Line)
            right = std::max(right, sketch::pointOf(proof, c.p1).x);
    return read.error.empty() && read.unitSaid && read.lines == 4 && read.arcs == 3 &&
           std::abs(right - 62) < .001;
}
} // namespace bl::bench
