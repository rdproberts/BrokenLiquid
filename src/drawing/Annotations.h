#pragma once

// Annotations (PLAN.md 6.9): what their anchors are in a view, what they measure, and how they are
// drawn. An anchor is found again by name in the view's bodies after every rebuild; its value is
// measured on the model, never on the drawn lines.

#include "drawing/Display.h"
#include "drawing/DrawingModel.h"

#include <gp_Pnt.hxx>

#include <optional>
#include <vector>

namespace bl::drawing {

// What an anchor is in its view, in the view's coordinates (model mm).
struct AnchorGeometry {
    kernel::RefStatus status = kernel::RefStatus::Missing;
    std::optional<P2> point;      // a point, or an edge seen end on
    std::optional<Curve2> curve;  // an edge, or a cylinder's axis across the face
    std::optional<gp_Pnt> point3; // the point in the model
    bool round = false;           // a circle, an arc or a cylinder
    P2 center;                    // of a circle seen square on; a point of the axis
    double radius = 0.0;          // in the model
    bool across = false;          // round, seen from the side: `curve` is the axis (or the edge, a line)
    P2 axis;                      // across: the axis' direction (unit)
    double length = 0.0;          // of a straight edge, in the model
    std::vector<Curve2> seen;     // the lines of it that are drawn and not hidden

    bool found() const { return status != kernel::RefStatus::Missing; }
    // The place it stands for when one point is wanted: nearest to `from`.
    P2 nearest(P2 from) const;
};
AnchorGeometry geometryOf(const View& view, const Anchor& anchor);

// An anchor for a drawn line of the view. `near` (view coordinates): close to an end of the line,
// its end point; nullopt when the line's source is not known.
std::optional<Anchor> anchorFor(const View& view, int line, std::optional<P2> near = std::nullopt, double reach = 0.0);
Anchor edgeAnchor(const View& view, int body, const TopoDS_Edge& edge, Anchor::At at = Anchor::At::Whole);

// Finds every annotation of the sheet's anchors again: fills in their state, message and value.
void resolveAnnotations(const DrawingModel& model, Sheet& sheet);

// The dimension type two picks suggest (or one, with `b` null), with the text at `text` (view
// coordinates): which way it runs depends on where the text is put. Nullopt: nothing fits.
std::optional<DimensionType> dimensionFor(const View& view, const Anchor& a, const Anchor* b, P2 text);

// Where an annotation's `place` is counted from, on the sheet.
P2 originOf(const Sheet& sheet, const Annotation& annotation);

// "60", "Ø8 ±0.1", "4× Ø6.6 THRU"; notes: their text.
QString textOf(const DrawingModel& model, const Sheet& sheet, const Annotation& annotation);

// The callout of the hole or thread feature a face or edge of the part belongs to, in the drawing's
// units; empty if it is none.
QString holeText(const DrawingModel& model, const View& view, const Anchor& anchor, int count);
// The Hole feature that made the face or edge an anchor is on; null if none did.
const doc::Feature* holeOf(const View& view, const Anchor& anchor);
// The same for a Thread feature.
const doc::Feature* threadOf(const View& view, const Anchor& anchor);

// The kind of bill of materials that numbers a view's items: of the sheet's own table, or of one on
// another sheet.
assembly::BomKind bomKindOn(const DrawingModel& model, const Sheet& sheet, const View& view);
// An assembly item's number in that bill of materials (0: not in it). `on`: where in the component, which
// decides between the parts of a sub-assembly when they are listed.
int itemNumber(const DrawingModel& model, const Sheet& sheet, const View& view, const QUuid& component,
               const Anchor* on = nullptr, QString* length = nullptr);
// Where the length of a balloon's item starts (the middle of its base line): under the circle, or above it when
// the leader goes down from there.
P2 balloonLengthAt(P2 centre, double radius, P2 tip, double height);
// The component of the view's assembly a drawn body belongs to; null for parts.
QUuid componentOf(const View& view, int body);
// The same, followed by the components inside it down to the part.
std::vector<QUuid> componentPathOf(const View& view, int body);
// A component can supply several profiles. A named face tells them apart.
const kernel::Stock* stockAt(const View& view, const std::vector<QUuid>& path, const std::string& face);
// Whether `item` stands for the component at `path`, or for one it is inside. `stock`: what the body there is
// cut from; null: nothing.
bool isItemAt(const assembly::BomItem& item, const std::vector<QUuid>& path, const kernel::Stock* stock);

// A linear dimension (or a diameter seen from the side) with its text at `text`, on the sheet: the
// points it runs between, its direction and the width of its text. Nullopt for others.
struct DimensionLine {
    P2 a, b, along;
    double width = 0.0;
};
std::optional<DimensionLine> lineOf(const DrawingModel& model, const Sheet& sheet, const Annotation& n, P2 text);

// The annotation as drawn (nothing when it is dangling and has no geometry left).
std::vector<Item> itemsOf(const DrawingModel& model, const Sheet& sheet, const Annotation& annotation);

// The rows of a table, header first.
std::vector<QStringList> tableRows(const DrawingModel& model, const Sheet& sheet, const Annotation& table);
// Its column widths and row height, mm.
std::vector<double> tableColumns(const std::vector<QStringList>& rows, const Annotation& table, double textHeight);
inline double tableRowHeight(double textHeight) { return 2.0 * textHeight; }

// A length as dimensions show it: without the unit, and without trailing zeros in metric drawings.
QString lengthText(double mm, const DrawingModel& model, int decimals = -1);
QString angleText(double radians, const DrawingModel& model, int decimals = -1);

} // namespace bl::drawing
