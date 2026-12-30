#pragma once

#include "assembly/Context.h"
#include "board/BoardHousing.h"
#include "board/BoardImport.h"
#include "doc/Rebuild.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <TopLoc_Location.hxx>
#include <cmath>

namespace bl::bench {

// The opening is in the lid and the fixing bosses start on a separate base.
struct BoardHousing {
    assembly::AssemblyModel assembly;
    doc::Document housing{doc::DocumentType::Part, "Housing"};
    doc::Document card{doc::DocumentType::Part, "Board"};
    doc::Feature holes, bosses;
    QUuid board;

    explicit BoardHousing(board::Snapshot data, double tilt = 0, std::string reference = "J1") {
        board = board::applyBoard(card, data);
        housing.transact("Plates", [&](doc::PartModel& m) {
            doc::addImport(m, BRepPrimAPI_MakeBox(gp_Pnt(-5, -65, 0), 100, 70, 2).Shape(), "Base", {});
            gp_Trsf slope;
            slope.SetRotation(gp_Ax1(gp_Pnt(6, -30, 20), gp::OY().Direction()), tilt);
            doc::addImport(m, BRepPrimAPI_MakeBox(gp_Pnt(-5, -65, 18), 100, 70, 2).Shape()
                                  .Moved(TopLoc_Location(slope)), "Lid", {});
            return true;
        });
        assembly.components.resize(2);
        auto& pcb = assembly.components.front();
        pcb.part = std::make_shared<doc::PartModel>(card.model());
        pcb.fileId = pcb.part->fileId;
        pcb.placement.position.SetZ(9);
        auto& shell = assembly.components.back();
        shell.part = std::make_shared<doc::PartModel>(housing.model());
        shell.fileId = shell.part->fileId;
        holes.type = doc::FeatureType::Openings;
        auto fit = std::make_shared<doc::BoardFit>();
        fit->places.emplace_back().label = reference;
        holes.boardFit = fit;
        for (const auto& b : housing.model().bodies) {
            for (const auto& [face, name] : b.named.faces) {
                const auto plane = kernel::planeOfFace(face);
                if (plane && plane->Axis().Direction().Z() > 0.9 && plane->Location().Z() > 15)
                    holes.plastic.face = kernel::referenceTo(b.named, face);
            }
        }
        bosses.type = doc::FeatureType::Plastic;
        bosses.boardFit = std::make_shared<doc::BoardFit>();
    }

    void build() {
        for (const auto* f : {&holes, &bosses}) {
            auto error = board::fitHousing(housing, assembly, assembly.components.front().id, board, *f, false);
            if (!error.isEmpty()) throw std::runtime_error(error.toStdString());
        }
        assembly.components.back().part = std::make_shared<doc::PartModel>(housing.model());
    }

    void move() {
        assembly.components.front().placement.position += gp_XYZ(3, 0, 1);
        assembly::refreshReferences(assembly);
    }

    const doc::PartModel& result() const { return *assembly.components.back().part; }

    bool followed() const {
        auto* opening = result().feature(holes.id);
        auto* posts = result().feature(bosses.id);
        return opening && posts && opening->state != doc::FeatureState::Error && posts->state == doc::FeatureState::Ok &&
               std::abs(opening->boardFit->places.at(0).at[0] - 9) < 0.01 &&
               std::abs(posts->boardFit->places.at(0).at[2] - 10) < 0.01 && result().bodies.size() == 2;
    }
};

inline board::Snapshot housingBoard() {
    using namespace planar;
    auto data = std::make_shared<doc::BoardShape>();
    data->thickness = 1'600'000;
    auto mm = kPerMm;
    Point a{}, b{90 * mm, 0}, c{90 * mm, -60 * mm}, d{0, -60 * mm};
    data->outline = {{"1", a, b}, {"2", b, c}, {"3", c, d}, {"4", d, a}};
    data->holes = {{"H1", {5 * mm, -5 * mm}, 3 * mm}, {"H2", {85 * mm, -55 * mm}, 3 * mm}};
    auto& p = data->placements.emplace_back();
    p.reference = "J1";
    p.low = {-2 * mm, -mm};
    p.high = {2 * mm, mm};
    p.height = 9 * mm;
    p.at = {6 * mm, -30 * mm};
    return data;
}

} // namespace bl::bench
