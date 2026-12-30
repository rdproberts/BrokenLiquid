#pragma once

// How the parts of a circuit get their references: see Numbering.h.

#include <QHash>
#include <QUuid>
#include <nlohmann/json_fwd.hpp>

namespace bl::board {

struct NumberingRule {
    bool down = false;   // column after column, each from the top; otherwise row after row, each from the left
    int first = 1;       // where the numbers start
    bool byPage = false; // each page has a start of its own instead
    QHash<QUuid, int> pages; // these; the others start with 101, 201 and so on, by their place

    bool operator==(const NumberingRule&) const = default;
};

inline constexpr int kLastStart = 1'000'000;

nlohmann::json toJson(const NumberingRule& rule);
NumberingRule numberingFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::board
