#pragma once

#include <QString>

#include <optional>
#include <string_view>

namespace bl::electrical {

// What a pin does, for the checks of circuits and of wiring.
enum class PinKind {
    Unspecified,
    Passive, // resistors, connectors
    Input,
    Output,
    Bidirectional,
    TriState,
    OpenCollector, // pulls down only; several may be joined
    OpenEmitter,   // pulls up only
    PowerInput,    // takes a supply
    PowerOutput,   // gives one
    Ground,
    NotConnected, // must stay open
};
inline constexpr int kPinKinds = 12;

// The word files and tables use, such as "power-input".
std::string_view keyOf(PinKind kind);
std::optional<PinKind> pinKind(std::string_view key);
QString titleOf(PinKind kind); // "Takes power", for people

} // namespace bl::electrical
