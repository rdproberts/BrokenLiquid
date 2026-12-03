#pragma once

// Auto Dimension (PLAN.md 6.9): works out what a drawing has to say about a part, what its annotations
// already say, and adds the rest.
//
// Along each model axis the flat faces and the axes of holes and arcs are places; dimensions connect
// places, and the part is located when everything is connected. Sizes (diameters, radii, hole
// callouts, chamfers) each need saying once. Dimensions the part's sketches and features were made
// with are preferred, so that the drawing reads the way the part was designed; the rest counts from
// the edge.

#include "drawing/DrawingModel.h"

#include <QStringList>

#include <vector>

namespace bl::drawing {

struct DimensionCheck {
    int needed = 0;      // how many things the drawing has to say ...
    QStringList missing; // ... and those it does not

    bool complete() const { return missing.isEmpty(); }
};
// Looks at the part the sheet's first view shows. Swept and lofted faces are only checked for the
// dimensions of their sketches.
DimensionCheck checkDimensions(const DrawingModel& model, const Sheet& sheet);

struct AutoDimensionOptions {
    bool dimensions = true;
    bool centres = true; // centre marks and centrelines
    bool notes = true;   // radii, wall thickness and draft that hold everywhere, as a note
    bool arrange = true; // give them places
};
// Adds what is missing to the sheet's views and arranges it. Returns the new annotations.
std::vector<QUuid> autoDimension(DrawingModel& model, Sheet& sheet, const AutoDimensionOptions& options = {});

// Centre marks and centrelines for the holes and cylinders a view shows that have none yet.
std::vector<QUuid> addCentres(DrawingModel& model, Sheet& sheet, const QUuid& view);

// The dimensions of the sketches that lie square to the view, held by the sketches themselves (so
// also where the model has no edge to show for them). Those already there are left out.
std::vector<QUuid> addModelDimensions(DrawingModel& model, Sheet& sheet, const QUuid& view);

} // namespace bl::drawing
