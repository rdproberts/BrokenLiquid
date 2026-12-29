#pragma once

#include "planar/Area.h"

namespace bl::planar::detail {

// Signed 128-bit arithmetic on both toolchains. The high limb never approaches its limit
// for the working square (ADR 0016). Only the low limb is allowed to wrap.
using U = std::uint64_t;
struct Wide {
    Length high = 0;
    U low = 0;
    auto operator<=>(const Wide&) const = default;
    Wide operator-() const { return {-high - (low != 0), U(0) - low}; }
    Wide operator+(Wide b) const { return {high + b.high + (low + b.low < low), low + b.low}; }
    Wide operator-(Wide b) const { return *this + -b; }
    int sign() const { return high < 0 ? -1 : (high || low ? 1 : 0); }
    double value() const {
        if (high < 0) {
            return -(-*this).value();
        }
        return static_cast<double>(high) * 0x1p64 + static_cast<double>(low);
    }
};

inline Wide product(Length x, Length y) {
    const U a = x < 0 ? -x : x, b = y < 0 ? -y : y;
    const U al = std::uint32_t(a), ah = a >> 32, bl = std::uint32_t(b), bh = b >> 32;
    const U bottom = al * bl;
    const U mid = (bottom >> 32) + al * bh + ah * bl;
    const Wide out{static_cast<Length>(ah * bh + (mid >> 32)), (mid << 32) | std::uint32_t(bottom)};
    return (x < 0) == (y < 0) ? out : -out;
}

} // namespace bl::planar::detail
