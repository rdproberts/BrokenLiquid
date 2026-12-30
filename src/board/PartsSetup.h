#pragma once

// What the parts list of a design shows: see PartsList.h.

#include <QStringList>
#include <nlohmann/json_fwd.hpp>

namespace bl::board {

// Columns are named by the words below, which files and scripts use too. Any other word is a field of the parts, "Tolerance".
namespace column {
inline const QString kReferences = QStringLiteral("references"), kQuantity = QStringLiteral("quantity"), kValue = QStringLiteral("value"),
                     kPartNumber = QStringLiteral("part_number"), kMaker = QStringLiteral("maker"),
                     kAlternatives = QStringLiteral("alternatives"), kFootprint = QStringLiteral("footprint"),
                     kDescription = QStringLiteral("description"), kComponent = QStringLiteral("component"),
                     kDoNotFit = QStringLiteral("do_not_fit"), kLocked = QStringLiteral("locked"), kPage = QStringLiteral("page");
} // namespace column

struct PartsSetup {
    QStringList columns{column::kReferences, column::kQuantity,  column::kValue,        column::kFootprint,
                        column::kMaker,      column::kPartNumber, column::kAlternatives, column::kDoNotFit};
    bool notFitted = true; // parts that are not fitted have rows of their own, after the others; otherwise they are left out

    bool operator==(const PartsSetup&) const = default;
};

nlohmann::json toJson(const PartsSetup& setup);
PartsSetup partsSetupFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::board
