#include "board/CircuitRules.h"

#include "electrical/Json.h"

#include <QObject>

#include <algorithm>

namespace bl::board {
namespace {

using enum FindingWeight;
constexpr std::array<std::string_view, kCircuitFaults> kFaultKeys{
    "pins-clash", "supplies-meet", "supply-open", "input-open", "mark-in-use", "piece-missing", "reference", "one-pin",
    "pin-open",   "names-alike",   "bus-gap",     "no-symbol",  "no-footprint", "no-value",     "drawing"};

template <class T, std::size_t N>
std::optional<T> fromKey(const std::array<std::string_view, N>& keys, std::string_view key) {
    const auto it = std::ranges::find(keys, key);
    return it == keys.end() ? std::nullopt : std::optional(static_cast<T>(it - keys.begin()));
}

} // namespace

std::string_view keyOf(CircuitFault fault) { return kFaultKeys[static_cast<std::size_t>(fault)]; }
std::optional<CircuitFault> circuitFault(std::string_view key) { return fromKey<CircuitFault>(kFaultKeys, key); }

QString titleOf(CircuitFault fault) {
    switch (fault) {
    case CircuitFault::PinsClash: return QObject::tr("Pins that may not meet");
    case CircuitFault::SuppliesMeet: return QObject::tr("Supplies joined to each other");
    case CircuitFault::SupplyOpen: return QObject::tr("Supply pins that nothing feeds");
    case CircuitFault::InputOpen: return QObject::tr("Inputs that nothing drives");
    case CircuitFault::MarkInUse: return QObject::tr("\"Not connected\" on a connected pin");
    case CircuitFault::PieceMissing: return QObject::tr("Parts that are not drawn whole");
    case CircuitFault::Reference: return QObject::tr("References");
    case CircuitFault::OnePin: return QObject::tr("Nets that lead nowhere");
    case CircuitFault::PinOpen: return QObject::tr("Open pins");
    case CircuitFault::NamesAlike: return QObject::tr("Names that are nearly the same");
    case CircuitFault::BusGap: return QObject::tr("Signals of a bus that nothing uses");
    case CircuitFault::NoSymbol: return QObject::tr("Parts without a symbol");
    case CircuitFault::NoFootprint: return QObject::tr("Parts without a footprint");
    case CircuitFault::NoValue: return QObject::tr("Parts without a value");
    case CircuitFault::Drawing: return QObject::tr("Drawn, but without a meaning");
    }
    return {};
}

CircuitRules::CircuitRules() {
    weights.fill(Warning);
    for (const CircuitFault fault : {CircuitFault::PinsClash, CircuitFault::SuppliesMeet, CircuitFault::SupplyOpen, CircuitFault::InputOpen,
                                     CircuitFault::MarkInUse, CircuitFault::PieceMissing, CircuitFault::Reference, CircuitFault::NoSymbol}) {
        setWeight(fault, Error);
    }
}

// --- files ---------------------------------------------------------------------------------------------

using namespace electrical::files;

json toJson(const CircuitRules& rules) {
    const CircuitRules start;
    json j = json::object();
    for (int i = 0; i < kCircuitFaults; ++i) {
        const auto fault = static_cast<CircuitFault>(i);
        if (rules.weight(fault) != start.weight(fault)) {
            j["weights"][std::string(keyOf(fault))] = keyOf(rules.weight(fault));
        }
    }
    if (json pairs = toJson(rules.pairs); !pairs.is_null()) {
        j["pins"] = std::move(pairs);
    }
    for (const auto& [key, reason] : rules.ignored.asKeyValueRange()) {
        j["ignored"].push_back({{"what", key.toStdString()}, {"reason", reason.toStdString()}});
    }
    return j;
}

CircuitRules circuitRulesFrom(const json& j) {
    CircuitRules rules;
    if (j.contains("weights")) {
        for (const auto& [key, word] : j.at("weights").items()) {
            if (const auto fault = circuitFault(key)) { // a later version may look for more
                rules.setWeight(*fault, electrical::weightFrom(word));
            }
        }
    }
    if (j.contains("pins")) {
        rules.pairs = electrical::pinPairsFrom(j.at("pins"));
    }
    if (j.contains("ignored")) {
        for (const json& one : j.at("ignored")) {
            rules.ignored.insert(QString::fromStdString(value<std::string>(one, "what", {})), QString::fromStdString(value<std::string>(one, "reason", {})));
        }
    }
    return rules;
}

} // namespace bl::board
