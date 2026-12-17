#pragma once

#include "kernel/SheetMetal.h"

#include <QString>
#include <nlohmann/json_fwd.hpp>

namespace bl::doc {

struct SheetPreset {
    QString material;
    kernel::SheetRules rules;
};

std::vector<SheetPreset> sheetPresets();
void saveSheetPreset(const SheetPreset& preset);
nlohmann::json rulesJson(const kernel::SheetRules& rules);
kernel::SheetRules rulesFrom(const nlohmann::json& j);

} // namespace bl::doc
