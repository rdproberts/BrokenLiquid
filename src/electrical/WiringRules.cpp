#include "electrical/WiringRules.h"

#include "electrical/Json.h"

#include <QObject>
#include <QRegularExpression>

#include <algorithm>

namespace bl::electrical {
namespace {

using enum FindingWeight;
constexpr std::array<std::string_view, kWiringFaults> kFaultKeys{
    "supply-to-ground", "supplies-meet", "pins-clash", "plug-turned", "names-crossed", "same-direction", "pin-open",
    "pin-in-use",       "wire-open",     "pin-full",   "alike",       "wire-size",     "bundle-size",    "bend-tight",
    "no-component",     "no-harness",    "harness-old", "board-old",  "file-missing"};
constexpr std::array<std::string_view, kSignalMeanings> kMeaningKeys{"nothing", "ground", "supply", "sends", "receives"};

template <class T, std::size_t N> std::optional<T> fromKey(const std::array<std::string_view, N>& keys, std::string_view key) {
    const auto it = std::ranges::find(keys, key);
    return it == keys.end() ? std::nullopt : std::optional(static_cast<T>(it - keys.begin()));
}

// Names as they are common on boards and in data sheets.
const SignalWords& commonWords() {
    static const SignalWords words = [] {
        SignalWords w;
        const auto add = [&](SignalMeaning meaning, std::initializer_list<const char*> all) {
            for (const char* word : all) {
                w.insert(QLatin1String(word), meaning);
            }
        };
        add(SignalMeaning::Ground, {"GND", "AGND", "DGND", "PGND", "SGND", "GNDA", "GNDD", "GROUND", "VSS", "VSSA", "AVSS", "DVSS", "0V"});
        add(SignalMeaning::Supply, {"VCC", "VDD", "AVCC", "AVDD", "DVCC", "DVDD", "VDDA", "VDDD", "VDDIO", "VCCIO", "VIN", "VBUS", "VBAT", "VSYS", "V+", "#V", "#V#"});
        add(SignalMeaning::Sends, {"TX", "TXD", "SDO"});
        add(SignalMeaning::Receives, {"RX", "RXD", "SDI"});
        add(SignalMeaning::Nothing, {"EN", "ENABLE", "ON", "OFF", "OK", "GOOD", "PG", "DET", "DETECT", "SENSE", "SNS", "FB", "MON", "FAULT", "ALERT", "CTRL", "SEL", "LED"});
        return w;
    }();
    return words;
}

// SENSOR_5V, +3.3V, V+, USB-TX1. A sign belongs to the word it touches at its beginning or the very end.
QStringList wordsOf(const QString& name) {
    static const QRegularExpression between(QStringLiteral("[\\s_/:,()\\[\\]]+|(?<=[A-Za-z0-9])[-+](?=[A-Za-z0-9])|\\.(?![0-9])|(?<![0-9])\\."));
    return name.toUpper().split(between, Qt::SkipEmptyParts);
}

// As in the table: with # for a number, and without the number behind it.
QStringList formsOf(QString word) {
    static const QRegularExpression number(QStringLiteral("[0-9]+(\\.[0-9]+)?")), behind(QStringLiteral("[0-9]+$"));
    QStringList forms{word};
    if (word.size() > 1 && (word.front() == QLatin1Char('+') || word.front() == QLatin1Char('-'))) {
        word.remove(0, 1);
        forms << word;
    }
    forms << QString(word).replace(number, QStringLiteral("#"));
    if (const QString bare = QString(word).remove(behind); !bare.isEmpty() && bare != word) {
        forms << bare;
    }
    return forms;
}

std::optional<double> voltsIn(const QString& word) {
    static const QRegularExpression volts(QStringLiteral("^([-+]?)([0-9]+(?:\\.[0-9]+)?)V([0-9]*)$"));
    const auto m = volts.match(word);
    if (!m.hasMatch() || (m.captured(2).contains(QLatin1Char('.')) && !m.captured(3).isEmpty())) {
        return std::nullopt;
    }
    const double value = (m.captured(3).isEmpty() ? m.captured(2) : m.captured(2) + QLatin1Char('.') + m.captured(3)).toDouble();
    return m.captured(1) == QLatin1String("-") ? -value : value;
}

} // namespace

std::string_view keyOf(WiringFault fault) { return kFaultKeys[static_cast<std::size_t>(fault)]; }
std::optional<WiringFault> wiringFault(std::string_view key) { return fromKey<WiringFault>(kFaultKeys, key); }
std::string_view keyOf(SignalMeaning meaning) { return kMeaningKeys[static_cast<std::size_t>(meaning)]; }
std::optional<SignalMeaning> signalMeaning(std::string_view key) { return fromKey<SignalMeaning>(kMeaningKeys, key); }

QString titleOf(WiringFault fault) {
    switch (fault) {
    case WiringFault::SupplyToGround: return QObject::tr("A supply joined to ground");
    case WiringFault::SuppliesMeet: return QObject::tr("Different supplies joined");
    case WiringFault::PinsClash: return QObject::tr("Pins that may not meet");
    case WiringFault::PlugTurned: return QObject::tr("Plugs wired the other way round");
    case WiringFault::NamesCrossed: return QObject::tr("Signals that have changed places");
    case WiringFault::SameDirection: return QObject::tr("TX to TX, RX to RX");
    case WiringFault::PinOpen: return QObject::tr("Pins without their wire");
    case WiringFault::PinInUse: return QObject::tr("Wires on pins that must stay open");
    case WiringFault::WireOpen: return QObject::tr("Wires with an open end");
    case WiringFault::PinFull: return QObject::tr("Too many wires in one pin");
    case WiringFault::Alike: return QObject::tr("Nearly the same twice");
    case WiringFault::WireSize: return QObject::tr("Wires too thick or too thin for the terminal");
    case WiringFault::BundleSize: return QObject::tr("Bundles too thick for a clip");
    case WiringFault::BendTight: return QObject::tr("Bends that are too tight");
    case WiringFault::NoComponent: return QObject::tr("Devices that are not in the assembly");
    case WiringFault::NoHarness: return QObject::tr("Wires in no harness");
    case WiringFault::HarnessOld: return QObject::tr("Harnesses out of date");
    case WiringFault::BoardOld: return QObject::tr("Different on the board");
    case WiringFault::FileMissing: return QObject::tr("Files that are missing");
    }
    return {};
}

QString titleOf(SignalMeaning meaning) {
    switch (meaning) {
    case SignalMeaning::Nothing: return QObject::tr("None of these");
    case SignalMeaning::Ground: return QObject::tr("Ground");
    case SignalMeaning::Supply: return QObject::tr("Supply");
    case SignalMeaning::Sends: return QObject::tr("Sends");
    case SignalMeaning::Receives: return QObject::tr("Receives");
    }
    return {};
}

Said saidBy(const QString& name, const SignalWords& words) {
    std::array<bool, kSignalMeanings> any{};
    Said said;
    for (const QString& word : wordsOf(name)) {
        for (const QString& form : formsOf(word)) {
            const auto known = words.constFind(form);
            if (known != words.cend()) {
                any[static_cast<std::size_t>(*known)] = true;
                if (*known == SignalMeaning::Supply && !said.volts) {
                    said.volts = voltsIn(word);
                }
                break;
            }
        }
    }
    const auto has = [&](SignalMeaning m) { return any[static_cast<std::size_t>(m)]; };
    if (has(SignalMeaning::Nothing)) {
        return {};
    }
    if (has(SignalMeaning::Ground)) { // 5V_GND is the ground of a supply
        return {SignalMeaning::Ground, {}};
    }
    if (has(SignalMeaning::Supply)) {
        said.meaning = SignalMeaning::Supply;
    } else if (has(SignalMeaning::Sends) != has(SignalMeaning::Receives)) {
        said.meaning = has(SignalMeaning::Sends) ? SignalMeaning::Sends : SignalMeaning::Receives;
    }
    return said;
}

WiringRules::WiringRules() : words(commonWords()) {
    weights.fill(Error);
    for (const WiringFault fault : {WiringFault::NamesCrossed, WiringFault::SameDirection, WiringFault::PinOpen, WiringFault::PinFull, WiringFault::Alike,
                                    WiringFault::NoComponent, WiringFault::NoHarness, WiringFault::HarnessOld, WiringFault::BoardOld}) {
        setWeight(fault, Warning);
    }
}

// --- files ---------------------------------------------------------------------------------------------

using namespace files;

json toJson(const WiringRules& rules) {
    const WiringRules start;
    json j = json::object();
    for (int i = 0; i < kWiringFaults; ++i) {
        const auto fault = static_cast<WiringFault>(i);
        if (rules.weight(fault) != start.weight(fault)) {
            j["weights"][std::string(keyOf(fault))] = keyOf(rules.weight(fault));
        }
    }
    if (json pairs = toJson(rules.pairs); !pairs.is_null()) {
        j["pins"] = std::move(pairs);
    }
    // Words that are new or mean something else, and those that were taken out.
    for (const auto& [word, meaning] : rules.words.asKeyValueRange()) {
        const auto before = start.words.constFind(word);
        if (before == start.words.cend() || *before != meaning) {
            j["words"][text(word)] = keyOf(meaning);
        }
    }
    for (const QString& word : start.words.keys()) {
        if (!rules.words.contains(word)) {
            j["words"][text(word)] = nullptr;
        }
    }
    for (const auto& [key, reason] : rules.ignored.asKeyValueRange()) {
        j["ignored"].push_back({{"what", text(key)}, {"reason", text(reason)}});
    }
    return j;
}

WiringRules wiringRulesFrom(const json& j) {
    WiringRules rules;
    if (j.contains("weights")) {
        for (const auto& [key, word] : j.at("weights").items()) {
            if (const auto fault = wiringFault(key)) { // a later version may look for more
                rules.setWeight(*fault, weightFrom(word));
            }
        }
    }
    if (j.contains("pins")) {
        rules.pairs = pinPairsFrom(j.at("pins"));
    }
    if (j.contains("words")) {
        for (const auto& [key, word] : j.at("words").items()) {
            const QString name = QString::fromStdString(key).toUpper();
            if (word.is_null()) {
                rules.words.remove(name);
            } else if (const auto meaning = word.is_string() ? signalMeaning(word.get<std::string>()) : std::nullopt) {
                rules.words.insert(name, *meaning);
            }
        }
    }
    each(j, "ignored", [&](const json& one) { rules.ignored.insert(string(one, "what"), string(one, "reason")); });
    return rules;
}

} // namespace bl::electrical
