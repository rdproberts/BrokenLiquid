#pragma once

#include <QString>

#include <array>

namespace bl::bench {

inline constexpr std::array acceptanceNames{
    "threads", "bracket", "bottle", "housing", "weld", "rows", "mesh", "plate", "gears", "vice", "bolted"};

struct AcceptanceResult {
    QString error;
    double editSeconds = 0; // for the perforated plate's time limit
};

// Build, change a driving value and verify both states. The caller owns the scratch directory.
AcceptanceResult acceptance(const QString& name, const QString& folder);

} // namespace bl::bench
