#pragma once

#include "doc/PartModel.h"

#include <nlohmann/json_fwd.hpp>

namespace bl::doc {

// Connection points that are kept apart from a part or STEP file that must stay as it is: in a file beside it, or in the user's
// own folder where that cannot be written.

nlohmann::json pointRecord(const ConnectionParams& params);
ConnectionParams readPointRecord(const nlohmann::json& record);

bool pointSource(const QString& source); // whether points can be kept beside such a file
bool isSeparate(const Feature& feature, const QString& source); // a point that is kept beside this file
// Adds those of a file that was just read. `personal`: the user's own folder, for tests.
void loadPoints(PartModel& model, const QString& source, const QString& personal = {});
// After an edit: writes them if they changed. False, with the reason, if that cannot be done.
bool syncPoints(const PartModel& before, const PartModel& after, const QString& source, QString& error,
                const QString& personal = {});
// After saving the part itself: those beside it are the ones it has now, wherever it has been in between.
bool savePoints(const PartModel& model, const QString& source, QString* error);

} // namespace bl::doc
