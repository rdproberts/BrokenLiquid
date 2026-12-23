#pragma once

#include "kernel/SheetMetal.h"

#include <QString>
#include <nlohmann/json_fwd.hpp>

namespace bl::doc {

struct SheetPreset {
    QString material;
    kernel::SheetRules rules;
    bool user = false; // of the user's own table; the others come with the program
};

std::vector<SheetPreset> sheetPresets();
// Adds a rule to the user's table, or with `replace` puts it in the place of the one there is for that material and
// thickness. Materials are the same whatever their capitals. Throws when it cannot be.
void saveSheetPreset(const SheetPreset& preset, bool replace = false);
// Takes a rule out of the user's table; false if it has none for them.
bool removeSheetPreset(const QString& material, double thickness);
nlohmann::json rulesJson(const kernel::SheetRules& rules);
kernel::SheetRules rulesFrom(const nlohmann::json& j);

} // namespace bl::doc
