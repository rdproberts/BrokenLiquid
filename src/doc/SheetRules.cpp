#include "doc/SheetRules.h"

#include "core/Paths.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <nlohmann/json.hpp>

namespace bl::doc {
namespace {
using nlohmann::json;

QString userFile() {
    return QDir(QString::fromStdU16String(paths::configDir().u16string())).filePath(QStringLiteral("sheet-metal.json"));
}

json readTable(const QString& name) {
    QFile file(name);
    if (!file.exists()) {
        return json::array();
    }
    if (!file.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Could not read the sheet metal rules.");
    }
    auto table = json::parse(file.readAll().toStdString());
    if (!table.is_array()) {
        throw std::runtime_error("Check the sheet metal rules file.");
    }
    return table;
}
} // namespace

json rulesJson(const kernel::SheetRules& r) {
    return {{"thickness", r.thickness}, {"radius", r.radius}, {"k", r.kFactor},
            {"relief", static_cast<int>(r.relief)}, {"width", r.reliefWidth}, {"depth", r.reliefDepth}};
}

kernel::SheetRules rulesFrom(const json& j) {
    kernel::SheetRules r;
    r.thickness = j.at("thickness");
    r.radius = j.at("radius");
    r.kFactor = j.at("k");
    r.relief = static_cast<kernel::SheetRelief>(j.value("relief", 0));
    r.reliefWidth = j.value("width", r.thickness);
    r.reliefDepth = j.value("depth", r.thickness + r.radius);
    return r;
}

std::vector<SheetPreset> sheetPresets() {
    std::vector<SheetPreset> presets;
    for (const auto& path : {QStringLiteral(":/sheet-metal.json"), userFile()}) {
        for (const auto& j : readTable(path)) {
            auto rules = rulesFrom(j);
            kernel::checkRules(rules);
            presets.push_back({QString::fromStdString(j.at("material").get<std::string>()), rules});
        }
    }
    return presets;
}

void saveSheetPreset(const SheetPreset& preset) {
    kernel::checkRules(preset.rules);
    const auto material = preset.material.trimmed().toStdString();
    if (material.empty()) {
        throw std::runtime_error("Name the material for this rule.");
    }
    const auto path = userFile();
    auto table = readTable(path);
    for (const auto& j : table) {
        if (j.at("material") == material && j.at("thickness") == preset.rules.thickness) {
            throw std::runtime_error("A user rule for this material and thickness already exists.");
        }
    }
    auto item = rulesJson(preset.rules);
    item["material"] = material;
    table.push_back(item);
    const auto data = QByteArray::fromStdString(table.dump(4));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        throw std::runtime_error("The sheet metal rules could not be saved.");
    }
}

} // namespace bl::doc
