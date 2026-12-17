#pragma once

#include "kernel/Analysis.h"
#include "kernel/Measure.h"

#include <AIS_InteractiveObject.hxx>

#include <QColor>

namespace bl::render {

QColor scaleColor(double fraction);
QColor draftColor(size_t group);
Handle(AIS_InteractiveObject) zebra(const TopoDS_Shape& shape, int width, double degrees);
Handle(AIS_InteractiveObject) colorMap(const kernel::Field& field);
Handle(AIS_InteractiveObject) draftMap(const TopoDS_Shape& shape, const kernel::DraftFaces& groups);
Handle(AIS_InteractiveObject) combLines(const std::vector<kernel::CombTooth>& teeth, double scale);
Handle(AIS_InteractiveObject) closestPoints(const kernel::PairMeasure& pair);

} // namespace bl::render
