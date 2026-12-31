#include "ui/board/BoardAreas.h"

#include "board/BoardExchange.h"

#include <AIS_Shape.hxx>

namespace bl::ui {

AreaBlocks boardAreaBlocks(const doc::PartModel& model, bool ofDesigns) {
    AreaBlocks blocks;
    if (!model.boardCount || (!ofDesigns && !model.prints.empty())) return blocks;
    for (const auto& f : model.features) {
        if (!f.board || !f.board->showAreas || f.board->areas.empty() || f.suppressed) continue;
        const auto* plate = model.body(f.body);
        if (!plate || !plate->visible) continue;
        try {
            const auto board = bl::board::resolvedBoard(model, f.id);
            for (const auto& area : board.areas) {
                // An unrestricted keep-out has no physical height. Use one
                // plate thickness as a visual marker, never as a clearance.
                const auto height = area.height.value_or(board.thickness);
                const auto shape = doc::boardPrism(area.boundary, height);
                const auto add = [&](bool bottom) {
                    gp_Trsf position;
                    position.SetTranslation(gp_Vec(0, 0, planar::toMm(bottom ? -height : board.thickness)));
                    Handle(AIS_Shape) block = new AIS_Shape(shape.Moved(TopLoc_Location(position)));
                    using Kind = doc::BoardShape::Area::Kind;
                    block->SetColor(area.height ? Quantity_NOC_SKYBLUE : area.kind == Kind::Copper ?
                                    Quantity_NOC_ORANGE : area.kind == Kind::Holes ? Quantity_NOC_MAGENTA :
                                    Quantity_NOC_RED);
                    block->SetTransparency(.78);
                    block->SetPolygonOffsets(Aspect_POM_Fill, 4, 4); // where it lies on the plate, the plate shows
                    blocks.push_back(block);
                };
                add(area.bottom);
                if (area.both) add(!area.bottom);
            }
        } catch (const std::exception&) {
            // An open or missing sketch must not stop the view updating.
            // Editing the areas or exporting reports the sketch problem.
        }
    }
    return blocks;
}

} // namespace bl::ui
