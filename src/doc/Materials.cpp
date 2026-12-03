#include "doc/Materials.h"

#include "core/Paths.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <QCoreApplication>

#include <fstream>

namespace bl::doc {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("Materials", text); }

} // namespace

std::vector<MaterialInfo> materialLibrary() {
    // Typical densities at room temperature.
    std::vector<MaterialInfo> out = {
        {tr("Plain carbon steel"), tr("Metals"), 7.85},
        {tr("Alloy steel"), tr("Metals"), 7.70},
        {tr("Stainless steel (304)"), tr("Metals"), 8.00},
        {tr("Grey cast iron"), tr("Metals"), 7.20},
        {tr("Aluminium 6061"), tr("Metals"), 2.70},
        {tr("Aluminium 7075"), tr("Metals"), 2.81},
        {tr("Brass"), tr("Metals"), 8.50},
        {tr("Bronze"), tr("Metals"), 8.80},
        {tr("Copper"), tr("Metals"), 8.96},
        {tr("Titanium (Ti-6Al-4V)"), tr("Metals"), 4.43},
        {tr("ABS"), tr("Plastics"), 1.04},
        {tr("PLA"), tr("Plastics"), 1.24},
        {tr("PETG"), tr("Plastics"), 1.27},
        {tr("Nylon 6/6"), tr("Plastics"), 1.14},
        {tr("Polycarbonate"), tr("Plastics"), 1.20},
        {tr("Acrylic (PMMA)"), tr("Plastics"), 1.18},
        {tr("Acetal (POM)"), tr("Plastics"), 1.41},
        {tr("Polypropylene"), tr("Plastics"), 0.90},
        {tr("Oak"), tr("Wood"), 0.75},
        {tr("Pine"), tr("Wood"), 0.50},
        {tr("Plywood"), tr("Wood"), 0.60},
    };
    const std::filesystem::path file = paths::configDir() / "materials.json";
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return out;
    }
    try {
        std::ifstream in(file);
        const nlohmann::json j = nlohmann::json::parse(in);
        for (const nlohmann::json& m : j) {
            const std::string name = m.value("name", std::string());
            const double density = m.value("density", 0.0);
            if (name.empty() || !(density > 0.0)) {
                continue;
            }
            out.push_back({QString::fromStdString(name),
                           QString::fromStdString(m.value("group", tr("My materials").toStdString())), density});
        }
    } catch (const std::exception& e) {
        spdlog::warn("materials: cannot read {}: {}", file.string(), e.what());
    }
    return out;
}

std::optional<Material> materialNamed(const QString& name, QString* error) {
    QStringList alike;
    for (const MaterialInfo& info : materialLibrary()) {
        if (info.name.compare(name, Qt::CaseInsensitive) == 0) {
            return Material{info.name, info.density};
        }
        if (!name.isEmpty() && info.name.contains(name, Qt::CaseInsensitive)) {
            alike << info.name;
        }
    }
    *error = alike.isEmpty() ? tr("There is no material \"%1\".").arg(name)
                             : tr("There is no material \"%1\", but: %2.").arg(name, alike.join(QStringLiteral(", ")));
    return std::nullopt;
}

} // namespace bl::doc
