#pragma once

#include "doc/PartModel.h"

#include <QString>

#include <optional>
#include <vector>

namespace bl::doc {

// A material a part can be made of (PLAN.md 6.7): for now just what mass properties need.
struct MaterialInfo {
    QString name;
    QString group;  // "Metals", "Plastics", "Wood", "My materials"
    double density; // g/cm³
};

// The built-in library (steels, aluminium alloys, plastics, brass, wood ...) followed by the
// user's own materials from materials.json in the settings folder, if there is one:
// [{"name": "...", "density": 1.23, "group": "..."}, ...] with density in g/cm³.
std::vector<MaterialInfo> materialLibrary();

// The one called `name` (whatever its case). Without one, `error` says so, and which sound alike.
std::optional<Material> materialNamed(const QString& name, QString* error);

} // namespace bl::doc
