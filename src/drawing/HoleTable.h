#pragma once

// Hole tables (PLAN.md 6.9): the holes a view shows end on, each with a tag beside it in the view and a row that says
// where it is, counted from the lower left corner of the part in the view, and what it is.

#include "drawing/Annotations.h"
#include "drawing/PartStudy.h"

namespace bl::drawing {

struct HoleTag {
    P2 at;        // the middle of the hole, in the view's coordinates (model mm)
    double radius = 0.0;
    QString text; // "A1": one letter for each kind of hole
};
struct HoleList {
    std::vector<QStringList> rows; // the table's, header first
    std::vector<HoleTag> tags;
    P2 zero;                       // the corner the places are counted from, in the view's coordinates
    std::vector<int> rounds;       // the holes, as in the PartStudy
};

// The holes a view shows, and those of a circuit board that a part stands on; none if it is not square to the part, or shows an assembly or a flat pattern.
HoleList holesIn(const DrawingModel& model, const View& view, const PartStudy& study);

// Fills in the rows and tags of a hole table again if its model changed.
void followHoles(const DrawingModel& model, const View& view, Annotation& table);

// The tags of a hole table, and the corner its places are counted from.
std::vector<Item> tagsOf(const DrawingModel& model, const Sheet& sheet, const Annotation& table);

// Whether the view has so many holes that a table reads better than dimensions and callouts.
bool wantsHoleTable(const View& view, const HoleList& holes);

} // namespace bl::drawing
