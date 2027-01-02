#pragma once

// How much something a check has found weighs, and which kinds of pin may be joined. The check of a circuit and the check of
// wiring both use it.

#include "electrical/PinKind.h"

#include <QMap>
#include <nlohmann/json_fwd.hpp>

#include <array>
#include <optional>
#include <string_view>

namespace bl::electrical {

enum class FindingWeight { Off, Warning, Error };
std::string_view keyOf(FindingWeight weight); // for files, Python and the command line: "off", "warning", "error"
std::optional<FindingWeight> findingWeight(std::string_view key);
FindingWeight weightFrom(const nlohmann::json& word); // from a file. Throws std::runtime_error
QString countedFindings(qsizetype errors, qsizetype warnings); // "3 errors, 1 warning", "Nothing found"

// Why something found may stay, by its key. An empty reason: it counts again. False: nothing was changed.
bool ignoreFinding(QMap<QString, QString>& ignored, const QString& key, const QString& reason);

class PinPairs {
public:
    PinPairs(); // those a new design starts with
    FindingWeight of(PinKind a, PinKind b) const { return m_weights[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)]; }
    void set(PinKind a, PinKind b, FindingWeight weight); // the same both ways
    bool operator==(const PinPairs&) const = default;

private:
    std::array<std::array<FindingWeight, kPinKinds>, kPinKinds> m_weights;
};
// Only the pairs that differ from the start. None: null.
nlohmann::json toJson(const PinPairs& pairs);
PinPairs pinPairsFrom(const nlohmann::json& list);

} // namespace bl::electrical
