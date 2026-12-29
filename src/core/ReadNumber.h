#pragma once

// std::from_chars for a double: the number at the start of a text, whatever the locale says a decimal
// point is. Apple's C++ library has it for whole numbers only, so there strtod does the work.

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#include <system_error>

#include <locale.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif

namespace bl {

// The same answers as std::from_chars(first, last, value), made with strtod. For macOS; elsewhere only
// the tests use it.
inline std::from_chars_result readNumberByStrtod(const char* first, const char* last, double& value) {
    const auto digit = [last](const char* p) { return p != last && *p >= '0' && *p <= '9'; };
    const char* p = first;
    if (p != last && *p == '-') {
        ++p;
    }
    const auto word = [&](const char* lower) {
        const char* q = p;
        for (; *lower; ++lower, ++q) {
            if (q == last || (*q | 0x20) != *lower) {
                return false;
            }
        }
        p = q;
        return true;
    };
    if (word("infinity") || word("inf")) {
        value = *first == '-' ? -HUGE_VAL : HUGE_VAL;
        return {p, std::errc()};
    }
    if (word("nan")) {
        value = std::nan("");
        return {p, std::errc()};
    }
    bool any = false;
    for (; digit(p); ++p) {
        any = true;
    }
    if (p != last && *p == '.' && (any || digit(p + 1))) {
        for (++p; digit(p); ++p) {
            any = true;
        }
    }
    if (!any) {
        return {first, std::errc::invalid_argument};
    }
    if (p != last && (*p == 'e' || *p == 'E')) {
        const char* q = p + 1;
        if (q != last && (*q == '+' || *q == '-')) {
            ++q;
        }
        if (digit(q)) {
            while (digit(q)) {
                ++q;
            }
            p = q;
        }
    }
    const std::string text(first, p); // ends where the number does
#ifdef _WIN32
    static const _locale_t plain = _create_locale(LC_NUMERIC, "C");
    const double read = _strtod_l(text.c_str(), nullptr, plain);
#else
    static const locale_t plain = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    const double read = strtod_l(text.c_str(), nullptr, plain);
#endif
    if (std::isinf(read) || (read == 0.0 && text.find_first_of("123456789") < text.find_first_of("eE"))) {
        return {p, std::errc::result_out_of_range}; // and `value` stays as it was
    }
    value = read;
    return {p, std::errc()};
}

inline std::from_chars_result readNumber(const char* first, const char* last, double& value) {
#ifdef __APPLE__
    return readNumberByStrtod(first, last, value);
#else
    return std::from_chars(first, last, value);
#endif
}

} // namespace bl
