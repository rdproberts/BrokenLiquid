#include "doc/SheetRules.h"

#include "core/Paths.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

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

void writeTable(const json& table) {
    const auto path = userFile();
    const auto data = QByteArray::fromStdString(table.dump(4));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        throw std::runtime_error("The sheet metal rules could not be saved.");
    }
}

bool isFor(const json& j, const QString& material, double thickness) {
    return QString::fromStdString(j.at("material").get<std::string>()).trimmed().compare(material.trimmed(), Qt::CaseInsensitive) == 0 &&
           std::abs(j.at("thickness").get<double>() - thickness) < 1e-6;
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
            presets.push_back({QString::fromStdString(j.at("material").get<std::string>()), rules, path == userFile()});
        }
    }
    return presets;
}

void saveSheetPreset(const SheetPreset& preset, bool replace) {
    kernel::checkRules(preset.rules);
    const QString material = preset.material.trimmed();
    if (material.isEmpty()) {
        throw std::runtime_error("Name the material for this rule.");
    }
    auto table = readTable(userFile());
    const auto known = std::ranges::find_if(table, [&](const json& j) { return isFor(j, material, preset.rules.thickness); });
    if (known != table.end() && !replace) {
        throw std::runtime_error("A user rule for this material and thickness already exists.");
    }
    auto item = rulesJson(preset.rules);
    item["material"] = material.toStdString();
    if (known != table.end()) {
        *known = item;
    } else {
        table.push_back(item);
    }
    writeTable(table);
}

bool removeSheetPreset(const QString& material, double thickness) {
    const auto table = readTable(userFile());
    json left = json::array();
    for (const json& j : table) {
        if (!isFor(j, material, thickness)) {
            left.push_back(j);
        }
    }
    if (left.size() == table.size()) {
        return false;
    }
    writeTable(left);
    return true;
}

} // namespace bl::doc
