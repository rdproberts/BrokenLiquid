#pragma once

#include "doc/PartModel.h"

namespace bl::doc {

struct CutRow {
    QString profile;
    double length, angle1, angle2;
    int count;
};

std::vector<CutRow> cutList(const PartModel& model);
std::vector<kernel::StockSection> sections();
kernel::StockSection readSection(const QString& file);
void saveSection(const SketchFeature& sketch, const QString& file);
void buildWeld(const PartModel& model, Feature& f, const std::vector<const SketchFeature*>& paths,
               BuildState& state);

} // namespace bl::doc
