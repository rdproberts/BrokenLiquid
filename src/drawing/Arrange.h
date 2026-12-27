#pragma once

// Where annotations go (PLAN.md 6.9, step 8): linear dimensions in lanes outside the view's outline,
// the shortest nearest; callouts and other leaders wherever they cover and cross the least.

#include "drawing/DrawingModel.h"

#include <QStringList>

#include <vector>

namespace bl::drawing {

// Gives the annotations `ids` places, keeping clear of everything else on the sheet, which stays.
// The views must be projected and the annotations resolved.
void arrange(const DrawingModel& model, Sheet& sheet, const std::vector<QUuid>& ids);

// The two halves of it. Linear dimensions only depend on their own view, so they can be done before
// the views have their final places on the sheet.
void arrangeLinear(const DrawingModel& model, Sheet& sheet, const QUuid& view, const std::vector<QUuid>& ids);
// Returns how bad the worst place is: 0 to 100 fine, from 300 on something is covered.
double arrangeLeaders(const DrawingModel& model, Sheet& sheet, const std::vector<QUuid>& ids);

// Balloons in a ring round the view, in the order of what they point at, so leaders do not cross.
void arrangeBalloons(const DrawingModel& model, Sheet& sheet, const QUuid& view, const std::vector<QUuid>& ids);

// What a view and its annotations take up on the sheet, its caption and section arrows included.
Box2 takenBy(const DrawingModel& model, const Sheet& sheet, const View& view);

// What lies outside the paper, wholly or in part, as it is told to the user: "the note \"INSPECT FIRST\"".
QStringList offPaper(const DrawingModel& model, const Sheet& sheet);

} // namespace bl::drawing
