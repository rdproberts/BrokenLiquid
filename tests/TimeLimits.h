#pragma once

#include <cstdlib>

// Time limits of the loose timing guards in the tests. They are set for a normal build; an
// AddressSanitizer build (PLAN.md 11.4) checks every memory access of this project's code, and
// every allocation of the modelling kernel goes through the sanitizer's allocator, so heavy
// modelling runs up to twenty times slower there and its limits are wider.

namespace bl::test {

#if defined(__SANITIZE_ADDRESS__)
inline constexpr double kTimeScale = 25.0;
#elif defined(__linux__) && defined(__aarch64__)
// Only the cross-build test runner sets this. Native ARM64 keeps the usual limits.
inline const double kTimeScale = std::getenv("BL_TEST_QEMU") ? 100.0 : 1.0;
#else
inline constexpr double kTimeScale = 1.0;
#endif

inline double timeLimit(double seconds) { return seconds * kTimeScale; }

inline const double kPlateEditSeconds = timeLimit(1.0);

} // namespace bl::test
