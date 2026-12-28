#include "Verify.h"

#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace bl::shove;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

void exercise(Scene scene) {
    using Clock = std::chrono::steady_clock;
    const auto base = fixture(scene);
    const Stroke stroke(base);
    const auto tips = motion();
    std::vector<Frame> frames;
    std::vector<double> times;
    size_t stopped = 0;
    for (auto tip : tips) {
        const auto start = Clock::now();
        auto frame = stroke.preview(tip);
        const auto elapsed = Clock::now() - start;
        times.push_back(std::chrono::duration<double, std::micro>(elapsed).count());
        const auto issue = verify(base, tip, frame);
        require(issue.empty(), std::string(name(scene)) + " step " + std::to_string(frames.size()) + " " + issue);
        require(stroke.saved().tracks == base && stroke.saved().drawing.empty(), "saved before click");
        stopped += frame.stop != Stop::None;
        frames.push_back(std::move(frame));
    }
    require(checked(scene, base, tips, frames), std::string(name(scene)) + " unexpected result");
    std::sort(times.begin(), times.end());
    std::cout << name(scene) << ": " << times.size() << " frames, " << stopped << " refused, median "
              << times[times.size() / 2] << " us, worst " << times.back() << " us\n";

    std::mt19937 rng(23000 + static_cast<unsigned>(scene));
    for (int i = 0; i < 200; ++i) {
        Point tip{static_cast<Length>(rng() % (11 * mm)), static_cast<Length>(rng() % (4 * mm)) - 2 * mm};
        const auto frame = stroke.preview(tip);
        const auto issue = verify(base, tip, frame);
        require(issue.empty(), std::string(name(scene)) + " random " + std::to_string(i) + " " + issue);
        require(verify(base, {}, stroke.preview({})).empty(), "random return");
    }
}

} // namespace

int main() try {
    using namespace bl::shove;
    for (auto scene : scenes) exercise(scene);
    Stroke trial(fixture(Scene::Eight));
    const Point tip{9 * mm, 0};
    const auto base = trial.saved();
    const auto limited = trial.preview(tip, 3);
    require(limited.stop == Stop::Depth && verify(base.tracks, tip, limited).empty(), "depth limit");
    const Point far{30 * mm, 0};
    const auto exhausted = trial.preview(far);
    require(exhausted.stop == Stop::NoRoom && verify(base.tracks, far, exhausted).empty(), "lead limit");
    const auto proposal = trial.preview(tip);
    require(trial.saved() == base && trial.click(tip) && trial.saved() == proposal, "click");
    Stroke locked(fixture(Scene::Locked));
    const auto unchanged = locked.saved();
    require(!locked.click(tip) && locked.saved() == unchanged, "rejected click");
    std::cout << "1,000 seeded moves and returns, depth, room and click checks passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
