#include "electrical/PinKind.h"

#include <QObject>

#include <algorithm>
#include <array>

namespace bl::electrical {
namespace {
constexpr std::array<std::string_view, kPinKinds> kKeys{
    "unspecified",    "passive",      "input",       "output",       "bidirectional", "tri-state",
    "open-collector", "open-emitter", "power-input", "power-output", "ground",        "not-connected"};
} // namespace

std::string_view keyOf(PinKind kind) { return kKeys[static_cast<std::size_t>(kind)]; }

QString titleOf(PinKind kind) {
    switch (kind) {
    case PinKind::Unspecified: return QObject::tr("Not said");
    case PinKind::Passive: return QObject::tr("Passive");
    case PinKind::Input: return QObject::tr("Input");
    case PinKind::Output: return QObject::tr("Output");
    case PinKind::Bidirectional: return QObject::tr("Both ways");
    case PinKind::TriState: return QObject::tr("Tri-state");
    case PinKind::OpenCollector: return QObject::tr("Open collector");
    case PinKind::OpenEmitter: return QObject::tr("Open emitter");
    case PinKind::PowerInput: return QObject::tr("Takes power");
    case PinKind::PowerOutput: return QObject::tr("Gives power");
    case PinKind::Ground: return QObject::tr("Ground");
    case PinKind::NotConnected: return QObject::tr("Not connected");
    }
    return {};
}

std::optional<PinKind> pinKind(std::string_view key) {
    const auto found = std::ranges::find(kKeys, key);
    if (found == kKeys.end()) return std::nullopt;
    return static_cast<PinKind>(found - kKeys.begin());
}

} // namespace bl::electrical
