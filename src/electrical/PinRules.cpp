#include "electrical/PinRules.h"

#include "electrical/Json.h"

#include <QObject>

#include <algorithm>

namespace bl::electrical {
namespace {

using enum PinKind;
using enum FindingWeight;
constexpr std::array<std::string_view, 3> kWeightKeys{"off", "warning", "error"};

} // namespace

std::string_view keyOf(FindingWeight weight) { return kWeightKeys[static_cast<std::size_t>(weight)]; }

std::optional<FindingWeight> findingWeight(std::string_view key) {
    const auto it = std::ranges::find(kWeightKeys, key);
    return it == kWeightKeys.end() ? std::nullopt : std::optional(static_cast<FindingWeight>(it - kWeightKeys.begin()));
}

FindingWeight weightFrom(const nlohmann::json& word) {
    const auto weight = word.is_string() ? findingWeight(word.get<std::string>()) : std::nullopt;
    if (!weight) {
        files::refuse("The weight of a finding is not \"off\", \"warning\" or \"error\".");
    }
    return *weight;
}

QString countedFindings(qsizetype errors, qsizetype warnings) {
    QStringList parts;
    if (errors) {
        parts << (errors == 1 ? QObject::tr("1 error") : QObject::tr("%1 errors").arg(errors));
    }
    if (warnings) {
        parts << (warnings == 1 ? QObject::tr("1 warning") : QObject::tr("%1 warnings").arg(warnings));
    }
    return parts.isEmpty() ? QObject::tr("Nothing found") : parts.join(QStringLiteral(", "));
}

bool ignoreFinding(QMap<QString, QString>& ignored, const QString& key, const QString& reason) {
    if (reason.trimmed().isEmpty()) {
        return ignored.remove(key) > 0;
    }
    ignored.insert(key, reason.trimmed());
    return true;
}

PinPairs::PinPairs() {
    for (auto& row : m_weights) {
        row.fill(Off);
    }
    // Two that push and pull at the same time, or a supply that is shorted.
    set(Output, Output, Error);
    set(Output, OpenCollector, Error);
    set(Output, OpenEmitter, Error);
    set(Output, PowerOutput, Error);
    set(Output, Ground, Error);
    set(OpenCollector, PowerOutput, Error);
    set(OpenEmitter, Ground, Error);
    set(PowerOutput, PowerOutput, Error);
    set(PowerOutput, Ground, Error);
    set(PowerInput, Ground, Error);
    // Right only while one of them is switched off, which the drawing does not say.
    set(Output, TriState, Warning);
    set(OpenCollector, OpenEmitter, Warning);
    set(TriState, OpenCollector, Warning);
    set(TriState, OpenEmitter, Warning);
    set(Bidirectional, PowerOutput, Warning);
    set(Bidirectional, Ground, Warning);
    set(TriState, PowerOutput, Warning);
    set(TriState, Ground, Warning);
    for (int kind = 0; kind < kPinKinds; ++kind) { // the maker says: leave it open
        set(NotConnected, static_cast<PinKind>(kind), Error);
    }
}

void PinPairs::set(PinKind a, PinKind b, FindingWeight weight) {
    m_weights[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = weight;
    m_weights[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)] = weight;
}

nlohmann::json toJson(const PinPairs& pairs) {
    const PinPairs start;
    nlohmann::json list;
    for (int a = 0; a < kPinKinds; ++a) {
        for (int b = a; b < kPinKinds; ++b) {
            const auto one = static_cast<PinKind>(a), other = static_cast<PinKind>(b);
            if (pairs.of(one, other) != start.of(one, other)) {
                list.push_back({{"a", keyOf(one)}, {"b", keyOf(other)}, {"weight", keyOf(pairs.of(one, other))}});
            }
        }
    }
    return list;
}

PinPairs pinPairsFrom(const nlohmann::json& list) {
    PinPairs pairs;
    for (const nlohmann::json& pair : list) {
        const auto a = pinKind(files::value<std::string>(pair, "a", {})), b = pinKind(files::value<std::string>(pair, "b", {}));
        if (a && b) { // a later version may know more kinds
            pairs.set(*a, *b, weightFrom(files::need(pair, "weight")));
        }
    }
    return pairs;
}

} // namespace bl::electrical
