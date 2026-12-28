#pragma once

#include "doc/PartModel.h"

namespace bl::doc {

struct CutRow {
    QString profile;
    double length, angle1, angle2;
    int count;
    QString cuts; // how the two ends lie to each other; empty where both are square
    size_t firstBody; // the member that gives this row its section
};

std::vector<CutRow> cutList(const PartModel& model);
std::vector<kernel::StockSection> sections();
kernel::StockSection readSection(const QString& file);
void saveSection(const SketchFeature& sketch, const QString& file);
// The section of the catalogue with this name and these sizes with its rounded corners, or without them.
kernel::StockSection withCorners(kernel::StockSection section, bool rounded);
// Marks the members of the finished part that run through one another with a warning.
void warnAboutOverlaps(PartModel& model, const BuildState& state);
void buildWeld(const PartModel& model, Feature& f, const std::vector<const SketchFeature*>& paths,
               BuildState& state);

} // namespace bl::doc
