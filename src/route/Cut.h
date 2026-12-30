#pragma once

#include <cmath>
#include <optional>
#include <stdexcept>

namespace bl::route {

// An empty field inherits the next wider setting. Lengths are in mm.
struct CutOptions {
    std::optional<double> start, end, slack, step;
    std::optional<bool> moving;
    bool operator==(const CutOptions&) const = default;
};

struct Cut {
    // Editable planning guesses. Without insertion data count no hidden
    // length. Allow two extra mm per 100 for handling and round up to
    // whole millimetres so a printed cut never asks for a fraction less.
    double start = 0, end = 0, slack = 2, step = 1;
    bool moving = false;

    void apply(const CutOptions& o) {
        start = o.start.value_or(start);
        end = o.end.value_or(end);
        slack = o.slack.value_or(slack);
        step = o.step.value_or(step);
        moving = o.moving.value_or(moving);
        if (!(start >= 0 && end >= 0 && slack >= 0 && step > 0 && std::isfinite(start + end + slack + step)))
            throw std::invalid_argument(
                "Use non-negative end allowances and slack, and a positive rounding step.");
    }

    double length(double curve) const {
        const double total = (curve + start + end) * (1 + slack / 100);
        const double ticks = total / step;
        // Keep a value already on a step there despite unit conversion
        // and curve integration noise at the last few binary places.
        const double count =
            std::abs(ticks - std::round(ticks)) <= 1e-13 * ticks ? std::round(ticks) : std::ceil(ticks);
        if (!(curve > 0 && count > 0 && std::isfinite(count * step)))
            throw std::invalid_argument("Check the cut length and rounding step.");
        return count * step;
    }
};

} // namespace bl::route
