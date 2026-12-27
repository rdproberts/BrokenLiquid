#pragma once

// Auto Drawing (PLAN.md 6.9): a finished drawing of a part or assembly in one step. It picks the front
// view and the scale, lays out front, top and side views with an isometric one, cuts a section when
// there is something inside to see, and adds dimensions, centre marks, callouts and notes; for
// assemblies the bill of materials and balloons. All of it stays editable.

#include "assembly/AssemblyRebuild.h"
#include "drawing/DrawingModel.h"

#include <QString>

#include <optional>

namespace bl::drawing {

struct AutoDrawingOptions {
    // Unset: the smallest that shows the model well, or the sheet's own when it has a border or annotations already.
    std::optional<Paper> paper;
    std::optional<Orientation> front;  // unset: the direction that shows the most
    bool section = true;
    bool isometric = true;
    bool dimensions = true;
    bool notes = true;
};

// Fills `sheet` (of `model`; it must have no views) with a drawing of `file`. False, with `error`,
// if the model cannot be opened.
bool autoDrawing(DrawingModel& model, Sheet& sheet, const QString& file, assembly::PartCache& cache,
                 const AutoDrawingOptions& options = {}, QString* error = nullptr);

// The three-view layout alone: front, top and side view of `file` at a scale that fits.
bool threeViews(DrawingModel& model, Sheet& sheet, const QString& file, assembly::PartCache& cache, QString* error = nullptr);

// A bill of materials for an assembly or a cut list for a frame. Null id for other views.
// A table of the holes the view shows end on, with a tag beside each. Null if it shows none.
QUuid addHoleTable(DrawingModel& model, Sheet& sheet, const QUuid& view);
QUuid addBom(DrawingModel& model, Sheet& sheet, const QUuid& view, assembly::BomKind kind = assembly::BomKind::TopLevel);
// A balloon for each item of the bill of materials that the view shows and that has none there yet.
std::vector<QUuid> autoBalloons(DrawingModel& model, Sheet& sheet, const QUuid& view);

// A place for a box of this size on the sheet that touches nothing, as near to `wanted` as there is.
std::optional<P2> freePlace(const DrawingModel& model, const Sheet& sheet, double width, double height, P2 wanted);

} // namespace bl::drawing
