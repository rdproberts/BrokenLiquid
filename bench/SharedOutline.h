#pragma once

#include "board/AssemblyForm.h"
#include "board/BoardHousing.h"
#include "board/SolidBoard.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <numbers>

namespace bl::bench {

// The plate follows the base of a case. The lid has a cut for J1 and a boss stands on the base at H1.
struct SharedOutline {
    assembly::AssemblyModel model;
    doc::Document housing{doc::DocumentType::Part, "Housing"};
    board::BoardDocument card{"Card", {}};
    doc::Feature opening, boss;
    QString error;

    SharedOutline() {
        using namespace board;
        constexpr auto mm = planar::kPerMm;
        housing.transact("Case", [&](doc::PartModel& m) {
            auto& base = m.features.emplace_back();
            base.type = doc::FeatureType::Primitive;
            base.name = "Base";
            base.primitive.width = 40;
            base.primitive.depth = 30;
            base.primitive.height = 2;
            doc::addImport(m, BRepPrimAPI_MakeBox(gp_Pnt(-30, -20, 18), 60, 40, 2).Shape(), "Lid", {});
            return true;
        });
        card.transact("Connector", [](Design& design) {
            Footprint f;
            f.name = "Socket";
            f.body.height = 11;
            f.pads = {{.number = "1", .at = {-mm, 0}, .size = {2 * mm, 2 * mm}},
                      {.number = "2", .at = {mm, 0}, .size = {2 * mm, 2 * mm}}};
            design.keep(f);
            Component connector{.id = QUuid::createUuid(), .reference = "J1", .footprint = f.name};
            design.circuit.components.append(connector);
            design.layout.placements.put(
                {.id = QUuid::createUuid(), .component = connector.id, .place = {{-6 * mm, 0}}});
            return true;
        });
        model.components.resize(2);
        auto& box = model.components[0];
        auto& board = model.components[1];
        box.name = "Housing";
        box.part = housing.forAssembly();
        box.fileId = housing.fileId();
        board.name = "Card";
        board.part = card.form().forAssembly();
        board.fileId = card.fileId();
        board.placement.position.SetZ(9);
        doc::ExternalReference rim;
        rim.source = box.id;
        for (const auto& b : box.part->bodies) {
            for (const auto& [face, role] : b.named.faces) {
                const auto plane = kernel::planeOfFace(face);
                if (!plane || plane->Axis().Direction().Z() < 0.9)
                    continue;
                if (plane->Location().Z() > 15)
                    opening.plastic.face = kernel::referenceTo(b.named, face);
                else
                    rim.face = kernel::referenceTo(b.named, face);
            }
        }
        error = projectOutline(card, model, board.id, rim, true);
        if (!error.isEmpty())
            return;
        card.form().edit("Hole", [&](doc::PartModel& part, Design& design) {
            part.sketch(design.form.outline)->sketch.addCircle(8, 0, 1.5);
            return true;
        });
        board.part = card.form().forAssembly();
        opening.type = doc::FeatureType::Openings;
        auto settings = std::make_shared<doc::BoardFit>();
        settings->places.emplace_back().label = "J1";
        opening.boardFit = settings;
        boss.type = doc::FeatureType::Plastic;
        boss.boardFit = std::make_shared<doc::BoardFit>();
        for (auto* feature : {&opening, &boss}) {
            error = fitHousing(housing, model, board.id, {}, *feature, false);
            if (!error.isEmpty())
                return;
            box.part = housing.forAssembly();
        }
        assembly::refreshReferences(model);
    }

    void widen() {
        if (!error.isEmpty())
            return;
        auto base = std::make_shared<doc::PartModel>(housing.model());
        base->features.front().primitive.width = 45;
        doc::rebuild(*base, &housing.model());
        model.components[0].part = std::move(base);
        model.components[1].placement.position.SetX(2);
        assembly::refreshReferences(model);
    }

    bool followed() const {
        if (!error.isEmpty())
            return false;
        const auto& box = *model.components[0].part;
        const auto* plate = model.components[1].part->body(board::solidPlate());
        const auto* cut = box.feature(opening.id);
        const auto* post = box.feature(boss.id);
        const auto near = [](double a, double b) { return std::abs(a - b) < 1.e-4; };
        return plate && cut && post && cut->state != doc::FeatureState::Error &&
               post->state == doc::FeatureState::Ok &&
               near(kernel::shapeVolume(plate->shape), (45 * 30 - std::numbers::pi * 2.25) * 1.6) &&
               near(kernel::shapeBounds(plate->shape)[0], -24.5) &&
               near(cut->boardFit->places.at(0).at[0], -4) && near(post->boardFit->places.at(0).at[0], 10);
    }
};

} // namespace bl::bench
