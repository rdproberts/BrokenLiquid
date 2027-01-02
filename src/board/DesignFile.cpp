#include "board/DesignFile.h"

#include "bl/Version.h"
#include "board/Component.h"
#include "board/Filling.h"
#include "board/Taken.h"
#include "doc/BoardConnectors.h"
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

constexpr std::array<const char*, 6> kEntries{"circuit", "layout", "parts", "settings", "rules", "form"};
const QString kModels = QStringLiteral("bodies/"), kCopper = QStringLiteral("copper.json");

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
    json fits = json::array();
    for (const auto& [pair, reason] : design.fits.asKeyValueRange()) {
        fits.push_back({{"first", text(pair.first)}, {"second", text(pair.second)}, {"reason", reason.toStdString()}});
    }
    json out{{"fileId", text(design.fileId)},
            {"units", {{"system", units::systemName(design.units.system)},
                       {"decimals", design.units.decimals},
                       {"angleDecimals", design.units.angleDecimals}}},
            {"pages", electrical::toJson(design.drafting)},
            {"list", toJson(design.list)}};
    if (!fits.empty()) {
        out["fits"] = std::move(fits);
    }
    if (json rules = toJson(design.circuitRules); !rules.empty()) {
        out["circuitCheck"] = std::move(rules);
    }
    for (const auto& [part, way] : design.connectors.asKeyValueRange()) {
        out["connectors"][part.toStdString()] = doc::boardWayNames.at(static_cast<std::size_t>(way));
    }
    return out;
}

void readSettings(const json& j, Design& design) {
    design.fileId = id(j, "fileId");
    const json& u = need(j, "units");
    design.units.system = units::systemFromName(value<std::string>(u, "system", "mm")).value_or(UnitSystem::Millimetre);
    design.units.decimals = std::clamp(value(u, "decimals", 2), 0, 8);
    design.units.angleDecimals = std::clamp(value(u, "angleDecimals", 2), 0, 6);
    if (j.contains("pages")) { // the first previews had none
        design.drafting = electrical::draftingFrom(j.at("pages"));
    }
    if (j.contains("list")) {
        design.list = partsSetupFrom(j.at("list"));
    }
    if (j.contains("circuitCheck")) {
        design.circuitRules = circuitRulesFrom(j.at("circuitCheck"));
    }
    if (j.contains("connectors")) {
        for (const auto& [part, way] : j.at("connectors").items()) {
            if (const auto known = doc::boardWay(way.get<std::string>())) {
                design.connectors.insert(QString::fromStdString(part), *known);
            }
        }
    }
    if (j.contains("fits")) {
        for (const auto& fit : j.at("fits")) {
            const auto a = id(fit, "first"), b = id(fit, "second");
            const auto reason = QString::fromStdString(fit.at("reason").get<std::string>()).trimmed();
            if (a != b && !reason.isEmpty()) {
                design.fits[std::minmax(a, b)] = reason;
            }
        }
    }
}

json manifestOf() { return {{"format", "BrokenLiquid"}, {"type", "board"}, {"schema", kDesignSchema}, {"app", kVersion}}; }

std::array<json, kEntries.size()> entriesOf(Design design) {
    followForm(design); // what is only in points so far would be lost
    return {toJson(design.circuit), toJson(withoutWhatAgrees(design)), partsJson(design), settingsJson(design), toJson(design.rules), toJson(design.form)};
}

// Nothing about when it was saved: the same design is the same file, and a change shows as the lines it changed.
json wholeOf(const Design& design) {
    json all = manifestOf();
    const auto parts = entriesOf(design);
    for (std::size_t i = 0; i < kEntries.size(); ++i) {
        all[kEntries[i]] = parts[i];
    }
    for (const auto& [name, model] : design.models.asKeyValueRange()) {
        all["bodies"][text(name)] = model.toBase64().toStdString();
    }
    return all;
}

bool isBoard(const json& all) {
    return all.is_object() && value<std::string>(all, "format", {}) == "BrokenLiquid" && value<std::string>(all, "type", {}) == "board";
}

void read(const json& all, Design& design) {
    design.circuit = circuitFrom(need(all, "circuit"));
    if (all.contains("layout")) { // the first previews had none
        design.layout = layoutFrom(all.at("layout"));
    }
    readParts(need(all, "parts"), design);
    if (all.contains("bodies")) {
        for (const auto& [name, model] : all.at("bodies").items()) {
            if (!model.is_string()) {
                refuse("a 3D model cannot be read");
            }
            design.models.insert(QString::fromStdString(name), QByteArray::fromBase64(QByteArray::fromStdString(model.get<std::string>())));
        }
    }
    readSettings(need(all, "settings"), design);
    if (all.contains("form")) {
        design.form = formFrom(all.at("form"));
    }
    if (all.contains("rules")) {
        design.rules = rulesFrom(all.at("rules"));
        design.rules.check(&design.circuit.classes);
    }
}

} // namespace

QByteArray plainTextOf(const Design& design) { return QByteArray::fromStdString(wholeOf(design).dump(1) + "\n"); }

std::optional<Design> designFrom(const QByteArray& text) {
    try {
        const json all = json::parse(text.toStdString());
        if (isBoard(all) && value(all, "schema", 0) == kDesignSchema) {
            Design design;
            read(all, design);
            return design;
        }
    } catch (const std::exception& e) {
        spdlog::warn("not a circuit to paste: {}", e.what());
    }
    return {};
}

bool saveDesign(const Design& design, const QString& path, QString* error, const QByteArray& thumbnail, bool plainText) {
    if (plainText) {
        if (!doc::writeFileSafely(path, plainTextOf(design), error)) {
            return false;
        }
    } else {
        json manifest = manifestOf();
        const auto parts = entriesOf(design);
        manifest["build"] = kBuildId;
        manifest["saved"] = text(QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        doc::ArchiveEntries entries{{QStringLiteral("manifest.json"), QByteArray::fromStdString(manifest.dump(2))}};
        for (std::size_t i = 0; i < kEntries.size(); ++i) {
            entries.emplace_back(QLatin1String(kEntries[i]) + QStringLiteral(".json"), QByteArray::fromStdString(parts[i].dump()));
        }
        for (const auto& [name, model] : design.models.asKeyValueRange()) {
            entries.emplace_back(kModels + name, model);
        }
        if (!design.fillings.isEmpty()) {
            entries.emplace_back(kCopper, QByteArray::fromStdString(toJson(design.fillings, design.layout).dump()));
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
        json all, copper;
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
                    if (name == std::string_view("form") && !archive->contains(QStringLiteral("form.json"))) continue;
                    if (name != std::string_view("layout") || archive->contains(QStringLiteral("layout.json"))) {
                        all[name] = entry(QLatin1String(name));
                    }
                }
                if (const auto it = archive->find(kCopper); it != archive->end()) {
                    copper = json::parse(it->second.toStdString(), nullptr, false); // it can be worked out again
                }
                for (const auto& [name, content] : *archive) {
                    if (name.startsWith(kModels) && name.size() > kModels.size()) {
                        out.design.models.insert(name.sliced(kModels.size()), content);
                    }
                }
            }
        }
        if (!isBoard(all)) {
            out.error = other;
            return out;
        }
        if (value(all, "schema", 0) > kDesignSchema) {
            out.error = QObject::tr("%1 was made with a newer version of BrokenLiquid (%2). Update to open it.")
                            .arg(fileName, string(all, "app"));
            return out;
        }
        read(all, out.design);
        followForm(out.design);
        takeNew(out.design); // nothing is said of parts that are as the circuit has them
        if (copper.is_object()) {
            out.design.fillings = fillingsFrom(copper, out.design.layout);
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
