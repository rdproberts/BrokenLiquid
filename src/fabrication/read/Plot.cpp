#include "fabrication/read/Parsing.h"

#include "planar/BoxIndex.h"

#include <QString>

#include <algorithm>
#include <array>
#include <iterator>
#include <numbers>
#include <ranges>

namespace bl::fabrication::read {
namespace detail {

std::string unescape(View s) {
    std::string value;
    while (!s.empty()) {
        if (s.starts_with("\\u") || s.starts_with("\\U")) {
            const size_t n = s[1] == 'u' ? 4 : 8;
            expect(s.size() >= n + 2, "Truncated Unicode escape.");
            unsigned code = 0;
            const auto result = std::from_chars(s.data() + 2, s.data() + n + 2, code, 16);
            expect(result.ec == std::errc{} && result.ptr == s.data() + n + 2 && code <= 0x10ffff &&
                       (code < 0xd800 || code > 0xdfff), "Invalid Unicode escape.");
            const char32_t ch = code;
            value += QString::fromUcs4(&ch, 1).toStdString();
            s.remove_prefix(n + 2);
        } else {
            value += s.front();
            s.remove_prefix(1);
        }
    }
    return value;
}

void attribute(Attributes& dictionary, View data) {
    const auto fields = split(data, ',');
    expect(!fields.front().empty(), "Missing attribute name.");
    auto& values = dictionary[std::string(fields.front())];
    values.clear();
    for (size_t i = 1; i < fields.size(); ++i) values.push_back(unescape(fields[i]));
}

constexpr double pi = std::numbers::pi;

Point transform(Point p, double degrees, double scale, int mirror) {
    const double angle = degrees * (pi / 180);
    const double x = (mirror & 1 ? -p.x : p.x) * scale;
    const double y = (mirror & 2 ? -p.y : p.y) * scale;
    return {nm(x * std::cos(angle) - y * std::sin(angle)), nm(x * std::sin(angle) + y * std::cos(angle))};
}

Area moved(const Area& area, Point offset, double degrees, double scale, int mirror) {
    auto rings = area.rings();
    for (auto& ring : rings) {
        for (auto& p : ring) {
            if (degrees || scale != 1 || mirror) p = transform(p, degrees, scale, mirror);
            p = checked(p + offset);
        }
    }
    return Area::clean(rings);
}

Area box(Point centre, Length width, Length height) {
    expect(width > 0 && height > 0, "Check the rectangle size.");
    const auto p = centre - Point{width / 2, height / 2};
    return Area::rectangle(p, p + Point{width, height});
}

Area polygon(int sides, Point centre, Length diameter, double rotation) {
    expect(sides >= 3 && sides <= 12 && diameter > 0, "Invalid regular polygon.");
    planar::Ring ring;
    for (int i = 0; i < sides; ++i) {
        const double a = rotation * (pi / 180) + i * (2 * pi) / sides;
        ring.push_back(centre + Point{nm(diameter * 0.5 * std::cos(a)), nm(diameter * 0.5 * std::sin(a))});
    }
    return Area(std::move(ring));
}

// Only tessellate when a polygon is requested. The original circular path
// stays available to consumers which can handle arcs exactly.
void append(planar::Ring& ring, const Edge& e) {
    if (e.centre) {
        const Point a = e.start - *e.centre, b = e.end - *e.centre;
        const double start = std::atan2(double(a.y), double(a.x));
        double angle = std::atan2(double(b.y), double(b.x)) - start;
        if (e.clockwise && angle >= 0) angle -= 2 * pi;
        if (!e.clockwise && angle <= 0) angle += 2 * pi;
        // From the radius of the start to that of the end, which rounding makes a little different.
        const double radius = std::hypot(double(a.x), double(a.y)), change = std::hypot(double(b.x), double(b.y)) - radius;
        expect(radius > 0, "Arc of zero radius.");
        // Match the planar library's chord tolerance. Always split a full turn.
        const double step = 2 * std::acos(1 - std::min(0.25, 200.0 / radius));
        const auto count = int(std::ceil(std::abs(angle) / step));
        expect(ring.size() + count < maxShapes, "Contour too large.");
        for (int i = 1; i < count; ++i) {
            const double t = start + angle * i / count, r = radius + change * i / count;
            ring.push_back(*e.centre + Point{nm(r * std::cos(t)), nm(r * std::sin(t))});
        }
    }
    ring.push_back(e.end);
}

} // namespace detail

Area Shape::polygons() const {
    if (kind == Flash) {
        if (mask) return detail::moved(*mask, at);
        return diameter > 0 ? Area::circle(at, (diameter + 1) / 2) : Area{};
    }
    if (kind == Stroke) {
        if (mask && !mask->empty()) {
            // Legacy rectangular strokes sweep the aperture without turning it.
            // Include the initial face and the strip traced out by each side.
            planar::Ring path{edge.start};
            detail::append(path, edge);
            std::vector<Area> strips{detail::moved(*mask, edge.start)};
            const auto& corners = mask->rings().front();
            for (size_t i = 1; i < path.size(); ++i) {
                Point a = corners.back();
                for (auto b : corners) {
                    strips.emplace_back(planar::Ring{a + path[i - 1], b + path[i - 1], b + path[i], a + path[i]});
                    a = b;
                }
            }
            return Area::join(strips);
        }
        if (diameter == 0) return {};
        const auto radius = (diameter + 1) / 2;
        if (!edge.centre) return Area::track(edge.start, edge.end, radius);
        const auto start = edge.start - *edge.centre, end = edge.end - *edge.centre;
        const auto length = [](Point p) { return std::llround(std::hypot(double(p.x), double(p.y))); };
        if (std::abs(length(start) - length(end)) <= 1)
            return Area::arcTrack(*edge.centre, edge.start, edge.end, edge.clockwise, radius);
        planar::Ring line{edge.start};
        detail::append(line, edge);
        std::vector<Area> parts;
        for (size_t i = 1; i < line.size(); ++i) parts.push_back(Area::track(line[i - 1], line[i], radius));
        return Area::join(parts);
    }
    std::vector<Area> filled;
    for (const auto& contour : contours) {
        if (contour.empty()) continue;
        planar::Ring ring{contour.front().start};
        for (const auto& e : contour) detail::append(ring, e);
        filled.emplace_back(std::move(ring));
    }
    return Area::join(filled);
}

// Clear exposures cut what was drawn before them, and not what comes after. That only matters where shapes lie over each other, so
// each gets the least depth that keeps its order with those: a file with a thousand changes from dark to clear has only a few.
Area Plot::polygons() const {
    struct Depth {
        std::vector<Area> dark, clear; // the clear ones cut the dark ones of this depth and of those before
    };
    std::vector<Depth> depths(1);
    const bool isCut = std::ranges::any_of(shapes, &Shape::clear);
    std::array<planar::BoxIndex, 2> where; // of the dark and the clear ones
    std::vector<std::size_t> depthOf(shapes.size());
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const bool clear = shapes[i].clear;
        Area area = shapes[i].polygons();
        if (area.empty()) {
            continue;
        }
        std::size_t depth = 0;
        if (isCut) {
            const planar::Bounds box = area.bounds();
            const std::vector<int> others = where[clear ? 0 : 1].meeting(box);
            if (clear && others.empty()) {
                continue; // it cuts nothing
            }
            for (const int k : others) {
                depth = std::max(depth, depthOf[static_cast<std::size_t>(k)] + (clear ? 0 : 1));
            }
            where[clear ? 1 : 0].put(static_cast<int>(i), box);
            depthOf[i] = depth;
            if (depth == depths.size()) {
                depths.emplace_back();
            }
        }
        (clear ? depths[depth].clear : depths[depth].dark).push_back(std::move(area));
    }
    std::vector<Area> left, cuts; // from the last to the first: the dark ones of a depth are cut by what is clear at theirs and later
    for (Depth& depth : depths | std::views::reverse) {
        std::ranges::move(depth.clear, std::back_inserter(cuts));
        left.push_back(Area::join(depth.dark));
        if (!cuts.empty()) {
            left.back() = left.back().subtract(cuts);
        }
    }
    return left.size() == 1 ? std::move(left.front()) : Area::join(left);
}

} // namespace bl::fabrication::read
