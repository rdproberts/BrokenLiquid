#pragma once

#include "doc/PartModel.h"

namespace bl::doc {

// X2 file function, when supplied by the board manufacturer.
QString boardLayer(const QString& file);
sketch::Sketch readBoard(const QString& outline, const QString& drills = {});
QUuid insertBoard(PartModel& model, sketch::Sketch outline);

} // namespace bl::doc
