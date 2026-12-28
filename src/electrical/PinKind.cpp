#include "electrical/PinKind.h"

#include <algorithm>
#include <array>

namespace bl::electrical {
namespace {
constexpr std::array<std::string_view, kPinKinds> kKeys{
    "unspecified",    "passive",      "input",       "output",       "bidirectional", "tri-state",
    "open-collector", "open-emitter", "power-input", "power-output", "ground",        "not-connected"};
} // namespace

std::string_view keyOf(PinKind kind) { return kKeys[static_cast<std::size_t>(kind)]; }

std::optional<PinKind> pinKind(std::string_view key) {
    const auto found = std::ranges::find(kKeys, key);
    if (found == kKeys.end()) return std::nullopt;
    return static_cast<PinKind>(found - kKeys.begin());
}

} // namespace bl::electrical
