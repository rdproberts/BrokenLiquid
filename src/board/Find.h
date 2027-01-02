#pragma once

// Finding something in a board by what is written on it: "R12", "10k", "SDA", or "U1.5" and "U1.SDA" for a pin.

#include "board/Chosen.h"

namespace bl::board {

struct Found {
    enum class Kind { Part, Net, Pin };
    Kind kind = Kind::Part;
    QString name;   // "R12"
    QString detail; // "10k, 0603"
    Chosen chosen;
};

// The likeliest first: what is called exactly so, what begins with it, parts with that value, and then what has it anywhere.
// Large and small letters are the same. Pins are found by their number only together with their part.
std::vector<Found> find(const Design& design, const QString& text);

} // namespace bl::board
