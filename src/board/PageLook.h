#pragma once

// How the names on a page are drawn. One can see how far a name reaches:
//   for its page alone   the plain name, along the wire
//   for all pages        in a flag: at the end of a wire, or on a pole beside one that goes on
//   a port of a block    a flag with a point at both ends

#include "drawing/Display.h"
#include "electrical/Page.h"

#include <optional>
#include <vector>

namespace bl::board {

// `goesOn`: a wire runs on from it in the direction the name is written.
std::vector<drawing::Item> itemsOf(const electrical::Label& label, bool goesOn);
std::vector<drawing::Item> labelsOf(const electrical::Page& page); // of all of them
std::vector<bool> goingOn(const electrical::Page& page); // for each of its labels, what itemsOf() asks
// The far end of a flag, halfway up: what is written beyond it begins there.
struct FlagEnd {
    drawing::P2 at;
    int turns = 0; // the way the flag points
};
FlagEnd flagEnd(const electrical::Label& label, bool goesOn);
// The direction in which a new label is written at this place: a flag away from the end of its wire, a plain name back along it,
// both along a wire that goes on. `pin`: the way a pin that stands there points, away from its symbol.
int turnsFor(const electrical::Page& page, const electrical::Label& label, std::optional<electrical::Side> pin = {});
double lengthOf(const electrical::Label& label); // of a plain name on its wire, mm
drawing::Label nameOf(const electrical::BlockUse& box, const electrical::BlockPin& pin); // written inside the box, beside the pin

} // namespace bl::board
