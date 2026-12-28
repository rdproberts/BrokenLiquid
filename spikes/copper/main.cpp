#include "Fixture.h"

#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>

// The best of five: other programs can only make a run slower.
int main() {
    using Clock = std::chrono::steady_clock;
    bool held = true;
    for (const bool mixed : {false, true}) {
        const bl::copper::Pour trial(mixed);
        bl::planar::Area shape;
        double ms = 1e9;
        for (int run = 0; run < 5; ++run) {
            const auto start = Clock::now();
            shape = trial.fill();
            ms = std::min(ms, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        }
        const double expected = mixed ? trial.lineSum() : static_cast<double>(trial.reference());
        const double error = std::abs(shape.area() - expected) / expected;
        held = held && error <= 1e-6 && ms < 100;
        std::cout << std::setprecision(12) << (mixed ? "Mixed shapes: " : "Rectangles: ") << trial.obstacles.size()
                  << " obstacles, " << ms << " ms, area " << shape.area() << " square nm, reference " << expected
                  << ", relative error " << error << '\n';
    }
    return held ? 0 : 1;
}
