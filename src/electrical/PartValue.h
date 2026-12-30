#pragma once

// Values of parts by their size: "4k7" and "4.7 kΩ" are the same, "0.1u 50V" comes after "100n 16V". What was typed is kept:
// this only reads it.

#include "electrical/Quantity.h"

#include <QString>

namespace bl::electrical {

struct PartValue {
    Quantity quantity = Quantity::None;
    std::optional<double> amount; // none: the value is only a text. Nine digits of it, so that the same value is the same number
    QString rest;                 // what else is said, "1%" or "16V", without spaces; all of a text

    // By kind, by size, and then by the rest as people sort names. Texts come last. 0: they mean the same.
    int compare(const PartValue& other) const;
    QString key() const; // the same for values that mean the same
};

// `likely`: what the part is known to have. Anything else has to be named: a resistor's "10" is 10 Ω, a diode's is no size.
PartValue valueOf(const QString& text, Quantity likely = Quantity::None);

// What parts with such references have as a value: resistance for "R".
Quantity quantityOf(const QString& prefix);

} // namespace bl::electrical
