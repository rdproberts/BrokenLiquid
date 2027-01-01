#include "route/Bow.h"

#include "route/PathMath.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::route {
namespace {
// Split at half the parameter. Moving the middle four poles together keeps the
// two tangents at the guides and gives one common tangent in the middle.
std::pair<Span, Span> split(const Span& s) {
    const Vector d = (s.end - s.start) / 3;
    const Vector a = s.kind == Span::Line ? s.start + d : s.control1;
    const Vector b = s.kind == Span::Line ? s.end - d : s.control2;
    Span left = s, right = s;
    left.kind = right.kind = Span::Cubic;
    left.control1 = (s.start + a) / 2;
    left.control2 = (s.start + 2 * a + b) / 4;
    right.control1 = (a + 2 * b + s.end) / 4;
    right.control2 = (b + s.end) / 2;
    left.end = right.start = (left.control2 + right.control1) / 2;
    left.offset = right.offset = 0;
    return {left, right};
}
} // namespace

Path bowed(const Path& path, double available, const Vector& down) {
    if (available <= path.length + 1e-7)
        return path;
    size_t best = path.spans.size();
    double longest = 0;
    for (size_t i = 0; i < path.spans.size(); ++i) {
        const auto& s = path.spans[i];
        if (s.kind != Span::Arc && s.from != s.to && s.length > longest) {
            longest = s.length;
            best = i;
        }
    }
    if (best == path.spans.size())
        throw std::invalid_argument("Allow a free run between guides to take up the slack.");
    const auto& span = path.spans[best];
    const auto [a, b] = split(span);
    const Vector chord = (span.end - span.start).normalized();
    // Its own bend counts when that is more than a slight one: it should not swing to and fro with the last digits.
    Vector side = a.end - (span.end + span.start) / 2 + down * (.05 * longest);
    side -= chord * side.dot(chord);
    side = side.norm() < 1e-3 * longest ? chord.unitOrthogonal() : side.normalized();
    Path out;
    out.spans = path.spans;
    out.spans.insert(out.spans.begin() + best, a);
    auto& left = out.spans[best];
    auto& right = out.spans[best + 1];
    right = b;
    const auto length = [&](double h) {
        // Handles of 0.364 of each half come closest to the bends of a cable that is held at both ends. Without
        // a bow they stay a third, so that the curve is what it was.
        const double grow = 1 + .0926 * std::min(1., 20 * h / longest);
        left.control1 = left.start + (a.control1 - a.start) * grow;
        right.control2 = right.end + (b.control2 - b.end) * grow;
        left.end = right.start = a.end + h * side;
        left.control2 = left.end + (a.control2 - a.end) * grow;
        right.control1 = right.start + (b.control1 - b.start) * grow;
        return left.at(1).distance + right.at(1).distance;
    };
    const double target = longest + (available - path.length);
    // The sum of the two chords bounds the length below. Bisect until
    // the material in the bow agrees with the cut to a tenth of a micron.
    double low = 0, high = target;
    for (int i = 0; i < 45; ++i) {
        const double h = (low + high) / 2;
        const double made = length(h);
        if (std::abs(made - target) < .0001)
            break;
        if (made > target)
            high = h;
        else
            low = h;
    }
    detail::measure(out, 0);
    return out;
}
} // namespace bl::route
