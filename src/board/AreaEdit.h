#pragma once

// Changes to the boundary of a copper area, for tools and scripts: its corners, its arcs, and copies on other layers. A side is
// told by the corner it begins at.

#include "board/Layout.h"

namespace bl::board {

struct Design;

// Why this cannot be a boundary, or a piece cut out of one. Empty: it can.
QString whyNot(const Contour& contour);

Point middleOf(const Contour& contour, int side); // on the side, halfway along it
struct OnSide {
    Point at;
    double distance = 0.0; // nanometres
};
OnSide nearestOn(const Contour& contour, int side, Point to);

// Arcs beside the corner keep their form: they are turned and stretched with the line between their ends.
Contour withCornerAt(Contour contour, int corner, Point to);
// One more corner in a side, as near to this place as the side goes. An arc becomes two that follow each other. The new corner
// is the one after `side`.
Contour withNewCorner(Contour contour, int side, Point near);
// The two sides that met there become a straight one.
Contour withoutCorner(Contour contour, int corner);
// An arc through this point, or a straight side when the point is no further than `flat` from the line between its ends.
Contour withArc(Contour contour, int side, Point over, Length flat);

// The point in steps of 45 degrees from the last one that is nearest to where somebody points.
Point inSteps(Point from, Point to);

// Copies of an area on other layers. A layer that has such an area for this net already gets none.
QList<QUuid> copyArea(Design& design, const QUuid& area, const QList<Layer>& to);

// What an area is called for people: "GND on Bottom copper".
QString nameOf(const Design& design, const CopperArea& area);

} // namespace bl::board
