#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace bl {
class Settings;

namespace sixaxis {

using Axes = std::array<double, 6>; // X, Y, Z, then rotations about X, Y, Z

struct State {
    Axes axes{};
    std::uint32_t buttons = 0;

    // Split reports retain the other axes until their next update.
    bool report(std::span<const std::uint8_t> bytes);
};

struct Options {
    double sensitivity = 1;
    Axes gain{1, 1, 1, 1, 1, 1};
    std::array<bool, 6> invert{};
    double deadZone = .05;
    bool dominant = false;
    bool lockTranslation = false;
    bool lockRotation = false;
    std::array<std::string, 32> buttons{"view.fit", "search", "view.isometric"};

    static Options read(const Settings& settings);
    void write(Settings& settings) const;
    bool operator==(const Options&) const = default;
};

bool isCommand(const std::string& id);

// Fractions of the view height, logarithmic zoom and angles in radians.
struct Motion {
    double x = 0, y = 0, zoom = 0;
    double pitch = 0, yaw = 0, roll = 0;
    bool operator==(const Motion&) const = default;
};

Motion motion(const Axes& axes, const Options& options, double seconds, bool sheet = false);

} // namespace sixaxis
} // namespace bl
