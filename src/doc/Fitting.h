#pragma once

#include "doc/PartModel.h"

namespace bl::doc {

struct FittingFamily {
    QString kind, name, material;
    QColor colour;
    std::vector<Fitting> choices;
};

const std::vector<FittingFamily>& fittingFamilies();
const FittingFamily* fittingFamily(const QString& kind);
QString fittingDescription(const Fitting& fitting);
QString fittingName(const Fitting& fitting);
std::optional<PartModel> fittingPart(const Fitting& fitting, QString* error);
void buildFitting(Feature& f, BuildState& state);
// The part's description and the like after a change of its sizes, as far as they still are what the sizes gave.
void updateFittingProperties(PartModel& m, const Feature& f, const PartModel* previous);

} // namespace bl::doc
