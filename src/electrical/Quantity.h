#pragma once

// Values of parts as people write them: "10k", "4k7", "4.7 kΩ", "100n", "0.1uF", "1R5".

#include <QStringView>

#include <optional>
#include <string_view>

namespace bl::electrical {

enum class Quantity { None, Resistance, Capacitance, Inductance, Frequency, Voltage, Current, Power };
inline constexpr int kQuantities = 8;

// The word files use, such as "resistance"; "" for none.
std::string_view keyOf(Quantity quantity);
std::optional<Quantity> quantityFrom(std::string_view key);

// In ohms, farads, henries, hertz, volts, amperes or watts. Empty: that is no value of this kind. A plain number is one only
// for a resistance: nobody writes 100 for 100 farads.
std::optional<double> amountOf(QStringView text, Quantity quantity);
bool sameAmount(double a, double b); // but for rounding: 4k7 and 4.7k

} // namespace bl::electrical
