#pragma once

// Time limits of the loose timing guards in the tests. They are set for a normal build; an
// AddressSanitizer build (PLAN.md 11.4) checks every memory access of this project's code and runs
// it a few times slower, so its limits are wider.

namespace bl::test {

#if defined(__SANITIZE_ADDRESS__)
inline constexpr double kTimeScale = 4.0;
#else
inline constexpr double kTimeScale = 1.0;
#endif

constexpr double timeLimit(double seconds) { return seconds * kTimeScale; }

inline constexpr double kPlateEditSeconds = timeLimit(1.0);

} // namespace bl::test
