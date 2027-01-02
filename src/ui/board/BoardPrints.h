#pragma once

#include "doc/PartModel.h"

#include <AIS_InteractiveObject.hxx>

namespace bl::ui {

// The copper and the print on the circuit boards of a part, as things to look at that nothing picks (see SolidPrint).
struct PrintShown { // what the user wants to see of them, in all windows
    bool copper = true, print = true;
    bool areas = false; // where the design keeps things out, as blocks
    bool operator==(const PrintShown&) const = default;
};
PrintShown printShown();
void showPrint(const PrintShown& shown);

std::vector<Handle(AIS_InteractiveObject)> boardPrints(const doc::PartModel& model, const PrintShown& shown);
Handle(AIS_InteractiveObject) litPrint(std::vector<doc::PrintLayer> layers); // in any display style, as something to lay over the board

} // namespace bl::ui
