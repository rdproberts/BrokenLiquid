#include "board/Supplies.h"

#include "core/Settings.h"
#include "electrical/BusName.h"

#include <QDir>
#include <QFileInfo>

#include <stdexcept>

namespace bl::board {
namespace {

constexpr const char* kKey = "board.supplies";

// The supply symbols of a folder. Files are only read again when they have changed.
struct ReadFile {
    qint64 time = 0, size = 0;
    std::shared_ptr<const electrical::Symbol> symbol; // null: it is no supply
};

const QHash<QString, ReadFile>& read(const QString& folder) {
    static QHash<QString, QHash<QString, ReadFile>> folders;
    QHash<QString, ReadFile> now;
    QHash<QString, ReadFile>& before = folders[folder];
    for (const QFileInfo& info : QDir(folder + QStringLiteral("/symbols")).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        const qint64 time = info.lastModified().toMSecsSinceEpoch(), size = info.size();
        if (const auto it = before.constFind(info.fileName()); it != before.cend() && it->time == time && it->size == size) {
            now.insert(info.fileName(), *it);
            continue;
        }
        ReadFile file{time, size, {}};
        if (QFile in(info.filePath()); in.open(QIODevice::ReadOnly) && in.readAll().contains("\"supply\"")) {
            try {
                if (auto symbol = electrical::loadSymbol(info.filePath()); symbol.supply) {
                    file.symbol = std::make_shared<const electrical::Symbol>(std::move(symbol));
                }
            } catch (const std::runtime_error&) { // the library itself says what is wrong with it
            }
        }
        now.insert(info.fileName(), std::move(file));
    }
    before = std::move(now);
    return before;
}

} // namespace

QList<SupplyKind> usualSupplies() {
    return {{"+3V3", "supply"}, {"+5V", "supply"}, {"+12V", "supply"}, {"VCC", "supply"}, {"VBAT", "supply"}, {"GND", "ground"},
            {"AGND", "ground-signal"}, {"CHASSIS", "ground-chassis"}, {"PE", "ground-protective"}};
}

QList<SupplyKind> suppliesOf(const Settings& settings) {
    const auto list = settings.get<nlohmann::json>(kKey, nullptr);
    if (!list.is_array()) {
        return usualSupplies();
    }
    QList<SupplyKind> out;
    for (const nlohmann::json& j : list) {
        if (j.is_object() && j.contains("name") && j["name"].is_string()) {
            const auto symbol = j.value("symbol", nlohmann::json("supply"));
            out.append({QString::fromStdString(j["name"].get<std::string>()),
                        symbol.is_string() ? QString::fromStdString(symbol.get<std::string>()) : QStringLiteral("supply")});
        }
    }
    return out;
}

void keepSupplies(Settings& settings, const QList<SupplyKind>& kinds) {
    nlohmann::json list = nlohmann::json::array();
    for (const SupplyKind& kind : kinds) {
        const QString why = kind.name.trimmed().isEmpty() ? QObject::tr("A supply needs a name.")
                            : electrical::isBus(kind.name) ? QObject::tr("%1 is the name of a bus, and a supply is one net.").arg(kind.name)
                                                           : electrical::faultOf(kind.name);
        if (!why.isEmpty()) {
            throw std::runtime_error(why.toStdString());
        }
        list.push_back({{"name", kind.name.trimmed().toStdString()}, {"symbol", kind.symbol.toStdString()}});
    }
    if (kinds == usualSupplies()) {
        settings.remove(kKey);
    } else {
        settings.set(kKey, list);
    }
    settings.save();
}

QList<SupplyKind> suppliesFor(const Design& design, const Settings& settings) {
    QList<SupplyKind> out = suppliesOf(settings);
    for (const Page& page : design.circuit.pages) {
        for (const electrical::Supply& supply : page.supplies) {
            if (const SupplyKind kind{supply.name, supply.symbol}; !out.contains(kind)) {
                out << kind;
            }
        }
    }
    return out;
}

bool isGround(const QString& name, const QString& symbol) {
    return symbol.startsWith(QStringLiteral("ground")) || name.contains(QStringLiteral("GND"), Qt::CaseInsensitive);
}

QStringList symbolFolders(const Libraries& libraries) {
    QStringList out;
    for (const auto& library : libraries.all()) {
        if (!library->readOnly()) {
            out << library->folder();
        }
    }
    return out;
}

std::vector<std::shared_ptr<const electrical::Symbol>> supplySymbols(const Design& design, const QStringList& folders) {
    std::map<QString, std::shared_ptr<const electrical::Symbol>> all;
    const auto add = [&](const electrical::SymbolSet& set) {
        for (const QString& name : set.names()) {
            if (const electrical::Symbol* symbol = set.find(name); symbol->supply) {
                all[name] = std::make_shared<const electrical::Symbol>(*symbol);
            }
        }
    };
    add(electrical::standardSymbols());
    for (const QString& folder : folders) {
        for (const ReadFile& file : read(folder)) {
            if (file.symbol) {
                all[file.symbol->name] = file.symbol;
            }
        }
    }
    add(*design.symbols);
    std::vector<std::shared_ptr<const electrical::Symbol>> out;
    for (const auto& [name, symbol] : all) {
        out.push_back(symbol);
    }
    return out;
}

std::shared_ptr<const electrical::Symbol> supplySymbol(const Design& design, const QStringList& folders, const QString& name) {
    for (const auto& symbol : supplySymbols(design, folders)) {
        if (symbol->name == name) {
            return symbol;
        }
    }
    return nullptr;
}

} // namespace bl::board
