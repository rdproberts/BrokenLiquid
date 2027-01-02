#pragma once

// What the check of a wiring project looks for, how much each thing weighs, which pins may be joined, and what common names of
// signals mean. A project keeps its own, with what somebody has looked at and wants to hear no more of. The check is in
// WiringCheck.h.

#include "electrical/PinRules.h"

#include <QList>
#include <QMap>

namespace bl::electrical {

enum class WiringFault { // in the order they are listed
    SupplyToGround,
    SuppliesMeet,  // two of different voltage, or two that both give power
    PinsClash,     // two outputs, or other kinds that may not meet
    PlugTurned,    // the pins of a plug are counted from the other end on one side
    NamesCrossed,  // two signals have changed places
    SameDirection, // TX to TX
    PinOpen,       // a wire is missing
    PinInUse,      // one on a pin that must stay open
    WireOpen,      // a wire with one end
    PinFull,       // more wires than the terminal takes
    Alike,         // tags or numbers that are nearly the same, or two devices for one component
    WireSize,      // too thick or too thin for the terminal
    BundleSize,    // too thick for a clip
    BendTight,
    NoComponent, // a device that the assembly does not have
    NoHarness,   // a wire that is in none
    HarnessOld,  // the table has changed since
    BoardOld,    // the board has
    FileMissing,
};
inline constexpr int kWiringFaults = 19;
std::string_view keyOf(WiringFault fault); // "supply-to-ground"
std::optional<WiringFault> wiringFault(std::string_view key);
QString titleOf(WiringFault fault); // "A supply joined to ground"

// What the name of a signal says.
enum class SignalMeaning {
    Nothing, // also the word that takes the meaning from the others: GND_DETECT is no ground
    Ground,
    Supply,
    Sends,
    Receives,
};
inline constexpr int kSignalMeanings = 5;
std::string_view keyOf(SignalMeaning meaning); // "nothing", "ground"
std::optional<SignalMeaning> signalMeaning(std::string_view key);
QString titleOf(SignalMeaning meaning);

// A name is taken apart into words: SENSOR_5V is SENSOR and 5V. Capital letters do not matter, and # stands for a number.
using SignalWords = QMap<QString, SignalMeaning>;

struct Said { // by a name
    SignalMeaning meaning = SignalMeaning::Nothing;
    std::optional<double> volts; // of a supply, if the name has them: 3V3, +12V
    bool operator==(const Said&) const = default;
};
Said saidBy(const QString& name, const SignalWords& words);

struct WiringRules {
    std::array<FindingWeight, kWiringFaults> weights; // at most: a pair of pins can weigh less
    PinPairs pairs;
    SignalWords words;
    QMap<QString, QString> ignored; // why something found may stay, by its key

    WiringRules(); // those a new project starts with
    FindingWeight weight(WiringFault fault) const { return weights[static_cast<std::size_t>(fault)]; }
    void setWeight(WiringFault fault, FindingWeight weight) { weights[static_cast<std::size_t>(fault)] = weight; }
    bool operator==(const WiringRules&) const = default;
};

nlohmann::json toJson(const WiringRules& rules); // only what differs from the start
WiringRules wiringRulesFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::electrical
