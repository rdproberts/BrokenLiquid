#pragma once

// What the electrical check of a circuit looks for, how much each thing weighs, and which kinds of pin may meet. A design keeps
// its own, with what somebody has looked at and wants to hear no more of. The check itself is in CircuitCheck.h.

#include "electrical/PinRules.h"

namespace bl::board {

using electrical::FindingWeight;
using electrical::findingWeight;
using electrical::keyOf;
using electrical::PinKind;

enum class CircuitFault { // in the order they are listed
    PinsClash,    // two outputs, or other kinds that may not meet
    SuppliesMeet, // two supplies on one net
    SupplyOpen,   // a pin that takes a supply, and nothing gives it one
    InputOpen,    // an input that nothing drives
    MarkInUse,    // "not connected" on a pin that is
    PieceMissing, // a gate or the supply pins of a part are not drawn
    Reference,    // two parts of one name, or a part without a number
    OnePin,       // a net that leads nowhere
    PinOpen,      // any other pin, without a mark that it is meant so
    NamesAlike,   // two nets whose names are one slip apart
    BusGap,       // signals of a bus that no wire takes
    NoSymbol,
    NoFootprint,
    NoValue,
    Drawing, // whatever else is drawn and means nothing
};
inline constexpr int kCircuitFaults = 15;

// The word that files, Python and the command line use: "pins-clash".
std::string_view keyOf(CircuitFault fault);
std::optional<CircuitFault> circuitFault(std::string_view key);
QString titleOf(CircuitFault fault); // "Pins that may not meet"

struct CircuitRules {
    std::array<FindingWeight, kCircuitFaults> weights; // at most: a pair of pins can weigh less
    electrical::PinPairs pairs;
    QMap<QString, QString> ignored; // why something found may stay, by its key

    CircuitRules(); // those a new design starts with
    FindingWeight weight(CircuitFault fault) const { return weights[static_cast<std::size_t>(fault)]; }
    void setWeight(CircuitFault fault, FindingWeight weight) { weights[static_cast<std::size_t>(fault)] = weight; }
    FindingWeight pair(PinKind a, PinKind b) const { return pairs.of(a, b); }
    void setPair(PinKind a, PinKind b, FindingWeight weight) { pairs.set(a, b, weight); }

    bool operator==(const CircuitRules&) const = default;
};

// Only what differs from the start.
nlohmann::json toJson(const CircuitRules& rules);
CircuitRules circuitRulesFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::board
