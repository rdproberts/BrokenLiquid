#pragma once

#include "fabrication/read/Gerber.h"

#include <charconv>
#include <cmath>
#include <stdexcept>

namespace bl::fabrication::read::detail {

using View = std::string_view;
inline constexpr size_t maxShapes = 1'000'000;
inline constexpr Length mm = planar::kPerMm, inch = 25'400'000;

inline void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

inline double real(View s) {
    if (s.starts_with('+')) s.remove_prefix(1);
    double n = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), n, std::chars_format::fixed);
    expect(r.ec == std::errc{} && r.ptr == s.data() + s.size() && std::isfinite(n), "Invalid decimal number.");
    return n;
}

inline int integer(View s) {
    int n = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
    expect(r.ec == std::errc{} && r.ptr == s.data() + s.size() && n >= 0, "Invalid unsigned integer.");
    return n;
}

inline Length nm(double n) {
    expect(std::abs(n) <= planar::kLimit, "Coordinate exceeds the working square.");
    return std::llround(n);
}

inline Point checked(Point p) {
    expect(std::abs(p.x) <= planar::kLimit && std::abs(p.y) <= planar::kLimit, "Position outside the board.");
    return p;
}

inline std::vector<View> split(View s, char separator) {
    std::vector<View> parts;
    for (;;) {
        const auto i = s.find(separator);
        parts.push_back(s.substr(0, i));
        if (i == View::npos) return parts;
        s.remove_prefix(i + 1);
    }
}

inline View digits(View& s) {
    const auto n = s.find_first_not_of("0123456789");
    const auto part = s.substr(0, n);
    s.remove_prefix(part.size());
    return part;
}

inline View decimal(View& s) {
    const auto rest = s;
    if (s.starts_with('+') || s.starts_with('-')) s.remove_prefix(1);
    digits(s);
    if (s.starts_with('.')) {
        s.remove_prefix(1);
        digits(s);
    }
    return rest.substr(0, rest.size() - s.size());
}

struct Format {
    Length unit = 0;
    int whole = 0, fraction = 0;
    bool padRight = false, relative = false;

    Length value(View s) const {
        expect(unit != 0, "Missing units.");
        if (!whole || s.find('.') != View::npos) return nm(real(s) * unit);
        const auto count = int(s.size()) - int(s.starts_with('-') || s.starts_with('+'));
        expect(count > 0 && count <= whole + fraction, "Check the coordinate format.");
        const int exponent = padRight ? whole - count : -fraction;
        return nm(real(s) * unit * std::pow(10.0, exponent));
    }
};

std::string unescape(View field);
void attribute(Attributes& dictionary, View data);
Area moved(const Area& area, Point offset, double degrees = 0, double scale = 1, int mirror = 0);
Point transform(Point p, double degrees, double scale, int mirror);
Area box(Point centre, Length width, Length height);
Area polygon(int sides, Point centre, Length diameter, double rotation);
void append(planar::Ring& ring, const Edge& e); // without its start; arcs as short straight lines
Area macro(View body, std::vector<double> arguments, Length unit, Plot& report);

} // namespace bl::fabrication::read::detail
