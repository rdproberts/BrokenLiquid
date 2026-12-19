#include "core/SixAxis.h"

#include "core/Settings.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::sixaxis {

bool State::report(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) return false;
    const int id = bytes.front();
    const auto data = bytes.subspan(1);
    if (id == 3 && !data.empty()) {
        buttons = 0;
        for (size_t i = 0; i < std::min<size_t>(4, data.size()); ++i) {
            buttons |= std::uint32_t(data[i]) << (8 * i);
        }
        return true;
    }
    if ((id != 1 && id != 2) || data.size() < 6) return false;
    const int n = id == 1 && data.size() >= 12 ? 6 : 3;
    for (int i = 0; i < n; ++i) {
        const auto v = std::int16_t(data[i * 2] | (data[i * 2 + 1] << 8));
        axes[(id == 2 ? 3 : 0) + i] = std::clamp(v / 350., -1., 1.);
    }
    return true;
}

bool isCommand(const std::string& id) {
    static constexpr const char* names[] = {
        "", "view.fit", "search", "view.front", "view.back", "view.left", "view.right", "view.top",
        "view.bottom", "view.isometric", "view.normalTo", "view.dimetric", "view.trimetric"};
    return std::ranges::find(names, id) != std::end(names);
}

Options Options::read(const Settings& settings) {
    Options s;
    s.sensitivity = std::clamp(settings.get("view.controller.speed", s.sensitivity), .1, 5.);
    s.deadZone = std::clamp(settings.get("view.controller.deadZone", s.deadZone), 0., .9);
    s.gain = settings.get("view.controller.gain", s.gain);
    for (auto& gain : s.gain) gain = std::clamp(gain, 0., 5.);
    s.invert = settings.get("view.controller.invert", s.invert);
    s.dominant = settings.get("view.controller.dominant", false);
    s.lockTranslation = settings.get("view.controller.lockTranslation", false);
    s.lockRotation = settings.get("view.controller.lockRotation", false);
    s.buttons = settings.get("view.controller.buttons", s.buttons);
    for (auto& command : s.buttons) {
        if (!isCommand(command)) command.clear();
    }
    return s;
}

void Options::write(Settings& settings) const {
    settings.set("view.controller.speed", sensitivity);
    settings.set("view.controller.deadZone", deadZone);
    settings.set("view.controller.gain", gain);
    settings.set("view.controller.invert", invert);
    settings.set("view.controller.dominant", dominant);
    settings.set("view.controller.lockTranslation", lockTranslation);
    settings.set("view.controller.lockRotation", lockRotation);
    settings.set("view.controller.buttons", buttons);
}

Motion motion(const Axes& axes, const Options& o, double seconds, bool sheet) {
    Axes a{};
    size_t strongest = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        if (i < 3 ? o.lockTranslation : (o.lockRotation || sheet)) continue;
        const double value = std::clamp(std::abs(axes[i]), o.deadZone, 1.);
        const double amount = (value - o.deadZone) / (1 - o.deadZone);
        a[i] = std::copysign(amount, axes[i]) * o.gain[i] * (o.invert[i] ? -1 : 1);
        if (std::abs(a[i]) > std::abs(a[strongest])) strongest = i;
    }
    if (o.dominant) {
        const double one = a[strongest];
        a.fill(0);
        a[strongest] = one;
    }
    const double t = o.sensitivity * seconds;
    const double turn = t * std::numbers::pi / 2;
    return {a[0] * t, a[1] * t, a[2] * t * 2, a[3] * turn, a[4] * turn, a[5] * turn};
}

} // namespace bl::sixaxis
