#pragma once

#include "doc/PartModel.h"

namespace bl::doc {

// Both preview and rebuild use the picks as they stood immediately before the feature.
void buildPlastic(Feature& f, const SketchFeature* sk, BuildState& state);
double bossCoreDiameter(const QString& size, bool pin);

} // namespace bl::doc
