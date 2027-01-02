#include "board/CircuitRules.h"

#include "electrical/Json.h"

#include <QObject>

#include <algorithm>
#include <stdexcept>

namespace bl::board {
namespace {

using enum PinKind;
using enum FindingWeight;
constexpr std::array<std::string_view, kCircuitFaults> kFaultKeys{
    "pins-clash", "supplies-meet", "supply-open", "input-open", "mark-in-use", "piece-missing", "reference", "one-pin",
    "pin-open",   "names-alike",   "bus-gap",     "no-symbol",  "no-footprint", "no-value",     "drawing"};
constexpr std::array<std::string_view, 3> kWeightKeys{"off", "warning", "error"};

template <class T, std::size_t N>
std::optional<T> fromKey(const std::array<std::string_view, N>& keys, std::string_view key) {
    const auto it = std::ranges::find(keys, key);
    return it == keys.end() ? std::nullopt : std::optional(static_cast<T>(it - keys.begin()));
}

} // namespace

std::string_view keyOf(CircuitFault fault) { return kFaultKeys[static_cast<std::size_t>(fault)]; }
std::string_view keyOf(FindingWeight weight) { return kWeightKeys[static_cast<std::size_t>(weight)]; }
std::optional<CircuitFault> circuitFault(std::string_view key) { return fromKey<CircuitFault>(kFaultKeys, key); }
std::optional<FindingWeight> findingWeight(std::string_view key) { return fromKey<FindingWeight>(kWeightKeys, key); }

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
    for (auto& row : pairs) {
        row.fill(Off);
    }
    // Two that push and pull at the same time, or a supply that is shorted.
    setPair(Output, Output, Error);
    setPair(Output, OpenCollector, Error);
    setPair(Output, OpenEmitter, Error);
    setPair(Output, PowerOutput, Error);
    setPair(Output, Ground, Error);
    setPair(OpenCollector, PowerOutput, Error);
    setPair(OpenEmitter, Ground, Error);
    setPair(PowerOutput, PowerOutput, Error);
    setPair(PowerOutput, Ground, Error);
    setPair(PowerInput, Ground, Error);
    // Right only while one of them is switched off, which the drawing does not say.
    setPair(Output, TriState, Warning);
    setPair(OpenCollector, OpenEmitter, Warning);
    setPair(TriState, OpenCollector, Warning);
    setPair(TriState, OpenEmitter, Warning);
    setPair(Bidirectional, PowerOutput, Warning);
    setPair(Bidirectional, Ground, Warning);
    setPair(TriState, PowerOutput, Warning);
    setPair(TriState, Ground, Warning);
    for (int kind = 0; kind < electrical::kPinKinds; ++kind) { // the maker says: leave it open
        setPair(NotConnected, static_cast<PinKind>(kind), Error);
    }
}

void CircuitRules::setPair(PinKind a, PinKind b, FindingWeight weight) {
    pairs[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = weight;
    pairs[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)] = weight;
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
    for (int a = 0; a < electrical::kPinKinds; ++a) {
        for (int b = a; b < electrical::kPinKinds; ++b) {
            const auto one = static_cast<PinKind>(a), other = static_cast<PinKind>(b);
            if (rules.pair(one, other) != start.pair(one, other)) {
                j["pins"].push_back({{"a", electrical::keyOf(one)}, {"b", electrical::keyOf(other)}, {"weight", keyOf(rules.pair(one, other))}});
            }
        }
    }
    for (const auto& [key, reason] : rules.ignored.asKeyValueRange()) {
        j["ignored"].push_back({{"what", key.toStdString()}, {"reason", reason.toStdString()}});
    }
    return j;
}

CircuitRules circuitRulesFrom(const json& j) {
    CircuitRules rules;
    const auto weightOf = [](const json& word) {
        const auto weight = word.is_string() ? findingWeight(word.get<std::string>()) : std::nullopt;
        if (!weight) {
            throw std::runtime_error("The weight of a finding is not \"off\", \"warning\" or \"error\".");
        }
        return *weight;
    };
    if (j.contains("weights")) {
        for (const auto& [key, word] : j.at("weights").items()) {
            if (const auto fault = circuitFault(key)) { // a later version may look for more
                rules.setWeight(*fault, weightOf(word));
            }
        }
    }
    if (j.contains("pins")) {
        for (const json& pair : j.at("pins")) {
            const auto a = electrical::pinKind(value<std::string>(pair, "a", {})), b = electrical::pinKind(value<std::string>(pair, "b", {}));
            if (a && b) {
                rules.setPair(*a, *b, weightOf(need(pair, "weight")));
            }
        }
    }
    if (j.contains("ignored")) {
        for (const json& one : j.at("ignored")) {
            rules.ignored.insert(QString::fromStdString(value<std::string>(one, "what", {})), QString::fromStdString(value<std::string>(one, "reason", {})));
        }
    }
    return rules;
}

} // namespace bl::board
