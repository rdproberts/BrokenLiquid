#include "route/Bundle.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <numbers>
#include <limits>
#include <numeric>

namespace bl::route {
namespace {

constexpr double kSame = 1e-4;   // of the thickest wire's radius: rings that differ less are the same one
constexpr int kMostPacked = 60; // beyond this the search takes too long to be of use

using Vector = std::vector<double>;

double dot(const Vector& a, const Vector& b) { return std::inner_product(a.begin(), a.end(), b.begin(), 0.0); }

// The wires as springs in a ring that is pulled closed: x and y of each, then the radius of the ring.
struct Springs {
    const std::vector<double>& radii;
    double pull = 0;

    // The energy, and how it changes with each value.
    double operator()(const Vector& v, Vector& change) const {
        const size_t n = radii.size();
        const double ring = v[2 * n];
        std::ranges::fill(change, 0.0);
        change[2 * n] = pull;
        double energy = pull * ring;
        for (size_t i = 0; i < n; ++i) {
            const double x = v[2 * i], y = v[2 * i + 1];
            const double out = std::hypot(x, y);
            if (const double deep = out + radii[i] - ring; deep > 0.0) {
                energy += deep * deep;
                change[2 * n] -= 2 * deep;
                if (out > 0.0) {
                    change[2 * i] += 2 * deep * x / out;
                    change[2 * i + 1] += 2 * deep * y / out;
                }
            }
            for (size_t j = i + 1; j < n; ++j) {
                const double dx = x - v[2 * j], dy = y - v[2 * j + 1], room = radii[i] + radii[j];
                const double square = dx * dx + dy * dy;
                if (square >= room * room || square == 0.0) {
                    continue;
                }
                const double apart = std::sqrt(square), deep = room - apart;
                energy += deep * deep;
                const double fx = 2 * deep * dx / apart, fy = 2 * deep * dy / apart;
                change[2 * i] -= fx, change[2 * i + 1] -= fy;
                change[2 * j] += fx, change[2 * j + 1] += fy;
            }
        }
        return energy;
    }
};

// Lets the springs come to rest (limited-memory BFGS: J. Nocedal, "Updating quasi-Newton matrices with limited storage",
// Mathematics of Computation 35, 1980). Keeps its arrays from one call to the next.
class Settler {
public:
    explicit Settler(size_t size) : m_slope(size), m_next(size), m_nextSlope(size), m_way(size) {
        for (Step& s : m_steps) {
            s.moved.resize(size), s.turned.resize(size);
        }
    }

    // Until no force is left that is stronger than `rest`.
    void operator()(const Springs& springs, Vector& v, double rest) {
        size_t known = 0; // of the last steps, the newest at m_steps[known - 1]
        double energy = springs(v, m_slope);
        for (int step = 0; step < 300 && dot(m_slope, m_slope) > rest * rest; ++step) {
            direction(known);
            const double down = dot(m_way, m_slope);
            double length = 1.0, reached = energy;
            bool found = false;
            for (int half = 0; down > 0.0 && half < 30 && !found; ++half, length *= 0.5) {
                for (size_t i = 0; i < v.size(); ++i) {
                    m_next[i] = v[i] - length * m_way[i];
                }
                reached = springs(m_next, m_nextSlope);
                found = reached <= energy - 1e-4 * length * down;
            }
            if (!found) { // the last steps say nothing about here: go on from the slope alone
                if (known == 0) {
                    return;
                }
                known = 0;
                continue;
            }
            if (known == m_steps.size()) {
                std::ranges::rotate(m_steps, m_steps.begin() + 1);
                --known;
            }
            Step& s = m_steps[known];
            for (size_t i = 0; i < v.size(); ++i) {
                s.moved[i] = m_next[i] - v[i];
                s.turned[i] = m_nextSlope[i] - m_slope[i];
            }
            if (const double curve = dot(s.moved, s.turned); curve > 1e-30) {
                s.rho = 1.0 / curve;
                ++known;
            }
            std::swap(v, m_next);
            std::swap(m_slope, m_nextSlope);
            energy = reached;
        }
    }

private:
    struct Step {
        Vector moved, turned;
        double rho = 0, alpha = 0;
    };

    void direction(size_t known) {
        m_way = m_slope;
        for (size_t k = known; k-- > 0;) {
            Step& s = m_steps[k];
            s.alpha = s.rho * dot(s.moved, m_way);
            for (size_t i = 0; i < m_way.size(); ++i) {
                m_way[i] -= s.alpha * s.turned[i];
            }
        }
        const double scale = known == 0 ? 0.25 : 1.0 / (m_steps[known - 1].rho * dot(m_steps[known - 1].turned, m_steps[known - 1].turned));
        for (double& w : m_way) {
            w *= scale;
        }
        for (size_t k = 0; k < known; ++k) {
            const Step& s = m_steps[k];
            const double beta = s.rho * dot(s.turned, m_way);
            for (size_t i = 0; i < m_way.size(); ++i) {
                m_way[i] += (s.alpha - beta) * s.moved[i];
            }
        }
    }

    Vector m_slope, m_next, m_nextSlope, m_way;
    std::array<Step, 6> m_steps;
};

// Moves the wires outwards until none overlap, and returns the radius of the ring that takes them all in.
double spread(const std::vector<double>& radii, Vector& v) {
    const size_t n = radii.size();
    double scale = 1.0;
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            const double apart = std::hypot(v[2 * i] - v[2 * j], v[2 * i + 1] - v[2 * j + 1]);
            scale = std::max(scale, (radii[i] + radii[j]) / std::max(apart, 1e-12) * (1 + 1e-14));
        }
    }
    double ring = 0.0;
    for (size_t i = 0; i < n; ++i) {
        v[2 * i] *= scale, v[2 * i + 1] *= scale;
        ring = std::max(ring, std::hypot(v[2 * i], v[2 * i + 1]) + radii[i]);
    }
    v[2 * n] = ring;
    return ring;
}

// The same numbers on every computer, which the standard library's distributions do not promise.
struct Chance {
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    double operator()() { // from -1 to 1
        state ^= state << 13, state ^= state >> 7, state ^= state << 17;
        return static_cast<double>(state >> 11) * 0x1p-52 - 1.0;
    }
};

struct Try {
    double ring = 0;
    Vector v;
};

// Three or more wires, the thickest first with a radius of 1.
Try search(const std::vector<double>& radii) {
    const size_t n = radii.size();
    const double least = (radii[0] + radii[1]) * (1 + 1e-9); // the two thickest side by side
    const double wide = std::sqrt(std::accumulate(radii.begin(), radii.end(), 0.0, [](double sum, double r) { return sum + r * r; }));
    Chance chance;
    Settler settle(2 * n + 1);
    const auto relax = [&](Vector v, std::initializer_list<double> pulls, double rest) {
        for (const double pull : pulls) {
            settle({radii, pull}, v, rest * pull);
        }
        Try t;
        t.ring = spread(radii, v);
        t.v = std::move(v);
        return t;
    };
    std::vector<Try> best; // the best three that differ
    const auto keep = [&best](Try t) {
        if (std::ranges::any_of(best, [&](const Try& b) { return std::abs(b.ring - t.ring) < kSame; })) {
            return;
        }
        best.insert(std::ranges::upper_bound(best, t.ring, {}, &Try::ring), std::move(t));
        if (best.size() > 3) {
            best.pop_back();
        }
    };
    // Three of four starts are one of the best rings with two different wires in each other's place, the others are new.
    // Until so many have ended in the best ring found: then it is hardly worth going on.
    const bool mixed = radii.front() > radii.back() * (1 + 1e-9);
    const auto any = [&chance](size_t below) { return std::min(below - 1, static_cast<size_t>((chance() + 1) * 0.5 * static_cast<double>(below))); };
    constexpr int kAgree = 6, kMostStarts = 150;
    for (int i = 0, agree = 0; i < kMostStarts && agree < kAgree; ++i) {
        Vector v(2 * n + 1);
        if (mixed && i % 4 != 0) {
            v = best[any(best.size())].v;
            size_t a = any(n), b = any(n);
            while (radii[a] == radii[b]) {
                a = any(n), b = any(n);
            }
            std::swap(v[2 * a], v[2 * b]);
            std::swap(v[2 * a + 1], v[2 * b + 1]);
        } else {
            for (size_t k = 0; k < 2 * n; ++k) {
                v[k] = chance() * wide;
            }
            v[2 * n] = wide;
        }
        Try t = relax(std::move(v), {0.3, 0.02}, 0.05);
        const double before = best.empty() ? std::numeric_limits<double>::max() : best.front().ring;
        agree = t.ring < before - kSame ? 1 : t.ring < before + kSame ? agree + 1 : agree;
        keep(std::move(t));
    }
    Try result = best.front();
    for (Try& t : best) {
        Try fine = relax(std::move(t.v), {1e-3, 3e-5, 1e-6, 3e-8}, 1e-3);
        if (fine.ring < result.ring) {
            result = std::move(fine);
        }
        if (result.ring <= least) {
            break;
        }
    }
    return result;
}

// Up to six equal wires stand in a ring, a seventh goes in the middle. That no smaller circle takes them was shown by
// U. Pirl, "Der Mindestabstand von n in der Einheitskreisscheibe gelegenen Punkten", Mathematische Nachrichten 40 (1969).
Packing equalWires(size_t n, double diameter) {
    Packing p;
    const size_t around = std::min<size_t>(n, 6);
    const double radius = around < 2 ? 0.0 : 0.5 * diameter / std::sin(std::numbers::pi / static_cast<double>(around));
    for (size_t i = 0; i < around; ++i) {
        const double angle = 2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(around);
        p.places.push_back({radius * std::cos(angle), radius * std::sin(angle)});
    }
    if (n == 7) {
        p.places.push_back({});
    }
    p.diameter = diameter + 2 * radius;
    return p;
}

} // namespace

Packing packed(std::span<const double> diameters) {
    std::vector<size_t> order;
    for (size_t i = 0; i < diameters.size(); ++i) {
        if (diameters[i] > 0.0 && std::isfinite(diameters[i])) {
            order.push_back(i);
        }
    }
    std::ranges::stable_sort(order, std::greater{}, [&](size_t i) { return diameters[i]; });
    Packing result;
    result.places.resize(diameters.size());
    const size_t n = order.size();
    if (n == 0) {
        return result;
    }
    const double thickest = diameters[order.front()], thinnest = diameters[order.back()];
    if (n <= 7 && thickest - thinnest <= 1e-9 * thickest) {
        const Packing p = equalWires(n, thickest);
        for (size_t i = 0; i < n; ++i) {
            result.places[order[i]] = p.places[i];
        }
        result.diameter = p.diameter;
        return result;
    }
    if (n == 2) {
        result.diameter = thickest + thinnest;
        result.places[order[0]].x = -0.5 * thinnest;
        result.places[order[1]].x = 0.5 * thickest;
        return result;
    }
    std::vector<double> radii(n);
    for (size_t i = 0; i < n; ++i) {
        radii[i] = diameters[order[i]] / thickest;
    }
    const Try t = search(radii);
    const double scale = thickest; // radii of 1 stand for the thickest wire's whole diameter
    for (size_t i = 0; i < n; ++i) {
        result.places[order[i]] = {0.5 * scale * t.v[2 * i], 0.5 * scale * t.v[2 * i + 1]};
    }
    result.diameter = scale * t.ring;
    return result;
}

double bundleDiameter(std::span<const double> diameters, const BundleRules& rules) {
    std::vector<double> sorted;
    std::ranges::copy_if(diameters, std::back_inserter(sorted), [](double d) { return d > 0.0 && std::isfinite(d); });
    std::ranges::sort(sorted, std::greater{});
    const size_t few = static_cast<size_t>(std::clamp(rules.packed, 1, kMostPacked));
    const double thickest = packed(std::span(sorted).first(std::min(few, sorted.size()))).diameter;
    if (sorted.size() <= few) {
        return thickest;
    }
    double around = 0.0;
    for (const double d : std::span(sorted).subspan(1)) {
        around += d * d;
    }
    return std::max(thickest, std::sqrt(sorted[0] * sorted[0] + around / std::clamp(rules.fill, 0.1, 1.0)));
}

} // namespace bl::route
