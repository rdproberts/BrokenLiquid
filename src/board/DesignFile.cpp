#include "board/DesignFile.h"

#include "bl/Version.h"
#include "board/Component.h"
#include "doc/Archive.h"
#include "electrical/Json.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QObject>

#include <spdlog/spdlog.h>

#include <array>

namespace bl::board {
namespace {

using namespace electrical::files;

constexpr std::array<const char*, 5> kEntries{"circuit", "layout", "parts", "settings", "rules"};
const QString kModels = QStringLiteral("bodies/");

json partsJson(const Design& design) {
    json symbols = json::array(), footprints = json::array();
    for (const QString& name : design.symbols->names()) {
        symbols.push_back(electrical::toJson(*design.symbols->find(name)));
    }
    for (const auto& footprint : design.footprints) {
        footprints.push_back(toJson(*footprint));
    }
    json j{{"symbols", std::move(symbols)}, {"footprints", std::move(footprints)}};
    for (const auto& part : design.parts) {
        j["components"].push_back(toJson(*part));
    }
    return j;
}

void readParts(const json& j, Design& design) {
    auto symbols = std::make_shared<electrical::SymbolSet>();
    each(j, "symbols", [&](const json& s) {
        electrical::Symbol symbol = electrical::symbolFrom(s);
        if (symbol.name.isEmpty() || symbols->find(symbol.name)) {
            refuse("a symbol has no name of its own");
        }
        symbols->add(std::move(symbol));
    });
    design.symbols = std::move(symbols);
    each(j, "footprints", [&](const json& f) {
        Footprint footprint = footprintFrom(f);
        if (footprint.name.isEmpty() || design.footprints.contains(footprint.name)) {
            refuse("a footprint has no name of its own");
        }
        design.keep(std::move(footprint));
    });
    each(j, "components", [&](const json& c) {
        LibraryPart part = partFrom(c);
        const QString name = part.name;
        if (design.parts.contains(name)) {
            refuse("a component has no name of its own");
        }
        design.parts.insert(name, std::make_shared<const LibraryPart>(std::move(part)));
    });
}

json settingsJson(const Design& design) {
    return {{"fileId", text(design.fileId)},
            {"units", {{"system", units::systemName(design.units.system)},
                       {"decimals", design.units.decimals},
                       {"angleDecimals", design.units.angleDecimals}}}};
}

void readSettings(const json& j, Design& design) {
    design.fileId = id(j, "fileId");
    const json& u = need(j, "units");
    design.units.system = units::systemFromName(value<std::string>(u, "system", "mm")).value_or(UnitSystem::Millimetre);
    design.units.decimals = std::clamp(value(u, "decimals", 2), 0, 8);
    design.units.angleDecimals = std::clamp(value(u, "angleDecimals", 2), 0, 6);
}

} // namespace

bool saveDesign(const Design& design, const QString& path, QString* error, const QByteArray& thumbnail, bool plainText) {
    json manifest{{"format", "BrokenLiquid"}, {"type", "board"}, {"schema", kDesignSchema}, {"app", kVersion}};
    const std::array<json, kEntries.size()> parts{toJson(design.circuit), toJson(design.layout), partsJson(design),
                                                 settingsJson(design), toJson(design.rules)};
    if (plainText) {
        // Nothing about when it was saved: the same design is the same file, and a change shows as the lines it changed.
        for (std::size_t i = 0; i < kEntries.size(); ++i) {
            manifest[kEntries[i]] = parts[i];
        }
        for (const auto& [name, model] : design.models.asKeyValueRange()) {
            manifest["bodies"][text(name)] = model.toBase64().toStdString();
        }
        if (!doc::writeFileSafely(path, QByteArray::fromStdString(manifest.dump(1) + "\n"), error)) {
            return false;
        }
    } else {
        manifest["build"] = kBuildId;
        manifest["saved"] = text(QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        doc::ArchiveEntries entries{{QStringLiteral("manifest.json"), QByteArray::fromStdString(manifest.dump(2))}};
        for (std::size_t i = 0; i < kEntries.size(); ++i) {
            entries.emplace_back(QLatin1String(kEntries[i]) + QStringLiteral(".json"), QByteArray::fromStdString(parts[i].dump()));
        }
        for (const auto& [name, model] : design.models.asKeyValueRange()) {
            entries.emplace_back(kModels + name, model);
        }
        if (!thumbnail.isEmpty()) {
            entries.emplace_back(QString::fromLatin1(doc::kThumbnailEntry), thumbnail);
        }
        if (!doc::writeArchive(path, entries, error)) {
            return false;
        }
    }
    spdlog::info("saved board {} ({} components)", path.toStdString(), design.circuit.components.size());
    return true;
}

LoadedDesign loadDesign(const QString& path) {
    LoadedDesign out;
    const QString fileName = QFileInfo(path).fileName();
    const QString other = QObject::tr("%1 is not a BrokenLiquid circuit board file.").arg(fileName);
    try {
        json all;
        QFile file(path);
        if (file.open(QIODevice::ReadOnly) && file.peek(64).trimmed().startsWith('{')) {
            out.plainText = true;
            all = json::parse(file.readAll().toStdString());
        } else {
            file.close();
            QString damaged;
            const auto archive = doc::readArchive(path, &damaged);
            if (!archive || !archive->contains(QStringLiteral("manifest.json"))) {
                out.error = damaged.isEmpty() ? other : damaged;
                return out;
            }
            const auto entry = [&](const QString& name) {
                const auto it = archive->find(name + QStringLiteral(".json"));
                if (it == archive->end()) {
                    refuse(text(name + QStringLiteral(".json is missing")));
                }
                return json::parse(it->second.toStdString());
            };
            all = entry(QStringLiteral("manifest"));
            if (all.is_object() && value<std::string>(all, "type", {}) == "board") { // or it is said below what it is
                for (const char* name : kEntries) {
                    if (name == std::string_view("rules") && !archive->contains(QStringLiteral("rules.json"))) continue;
                    if (name != std::string_view("layout") || archive->contains(QStringLiteral("layout.json"))) {
                        all[name] = entry(QLatin1String(name));
                    }
                }
                for (const auto& [name, content] : *archive) {
                    if (name.startsWith(kModels) && name.size() > kModels.size()) {
                        out.design.models.insert(name.sliced(kModels.size()), content);
                    }
                }
            }
        }
        if (!all.is_object() || value<std::string>(all, "format", {}) != "BrokenLiquid" || value<std::string>(all, "type", {}) != "board") {
            out.error = other;
            return out;
        }
        if (value(all, "schema", 0) > kDesignSchema) {
            out.error = QObject::tr("%1 was made with a newer version of BrokenLiquid (%2). Update to open it.")
                            .arg(fileName, string(all, "app"));
            return out;
        }
        out.design.circuit = circuitFrom(need(all, "circuit"));
        if (all.contains("layout")) { // the first previews had none
            out.design.layout = layoutFrom(all.at("layout"));
        }
        readParts(need(all, "parts"), out.design);
        if (all.contains("bodies")) {
            for (const auto& [name, model] : all.at("bodies").items()) {
                if (!model.is_string()) {
                    refuse("a 3D model cannot be read");
                }
                out.design.models.insert(QString::fromStdString(name), QByteArray::fromBase64(QByteArray::fromStdString(model.get<std::string>())));
            }
        }
        readSettings(need(all, "settings"), out.design);
        if (all.contains("rules")) {
            out.design.rules = rulesFrom(all.at("rules"));
            out.design.rules.check(&out.design.circuit.classes);
        }
    } catch (const std::exception& e) {
        out.error = QObject::tr("%1 could not be read: %2").arg(fileName, doc::readProblem(e));
        return out;
    }
    out.ok = true;
    spdlog::info("opened board {} ({} components)", path.toStdString(), out.design.circuit.components.size());
    return out;
}

} // namespace bl::board
