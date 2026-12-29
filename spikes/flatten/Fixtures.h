#pragma once

#include "route/Flatten.h"

#include <array>
#include <cmath>
#include <numbers>

namespace bl::trial {

namespace flat = route::flat;

inline void connect(flat::Harness& g, const std::string& id, const std::string& a, const std::string& b,
                    double length, double degrees, double diameter = 3) {
    const double angle = degrees * std::numbers::pi / 180;
    const flat::Direction axis{std::cos(angle), std::sin(angle), 0};
    g.segments.emplace(id, flat::Segment{a, b, length, diameter, axis, -axis});
}

inline void plug(flat::Harness& g, const std::string& id, double width = 32, double height = 18) {
    g.nodes[id] = {flat::Node::Connector, {width, height}};
}

inline void joint(flat::Harness& g, const std::string& id, flat::Node::Kind kind = flat::Node::Junction) {
    g.nodes[id] = {kind, {6, 6}};
}

// A row of paired drops from a trunk. The same construction gives the 200-connector case.
inline flat::Harness row(int pairs) {
    flat::Harness g;
    plug(g, "P1");
    g.trunk.push_back("P1");
    for (int i = 0; i < pairs; ++i) {
        const auto id = "T" + std::to_string(i + 1);
        joint(g, id);
        connect(g, id, g.trunk.back(), id, 62 + (i % 3) * 8, 0, 6);
        g.trunk.push_back(id);
        for (int j = 0; j < 2; ++j) {
            const auto p = "P" + std::to_string(2 + 2 * i + j);
            plug(g, p, 28 + (i % 4) * 3, 18);
            connect(g, p, id, p, 30 + (i * 47 + 21 * j) % 121, j ? -90 : 90);
        }
    }
    const auto last = "P" + std::to_string(2 + pairs * 2);
    plug(g, last);
    connect(g, "tail", g.trunk.back(), last, 80, 0, 5);
    g.trunk.push_back(last);
    return g;
}

inline flat::Harness loom(int index) {
    if (index == 0) {
        flat::Harness g;
        plug(g, "P1");
        plug(g, "P2", 40, 22);
        joint(g, "K1", flat::Node::Clip);
        joint(g, "K2", flat::Node::Clip);
        g.trunk = {"P1", "K1", "K2", "P2"};
        connect(g, "A", "P1", "K1", 80, 0);
        connect(g, "B", "K1", "K2", 135, 30);
        connect(g, "C", "K2", "P2", 55, 0);
        return g;
    }
    if (index == 1) {
        auto g = row(2);
        g.segments.at("T2").length = 450;
        g.segments.at("P2").length = 18;
        g.segments.at("P3").length = 23;
        return g;
    }
    if (index == 2) {
        auto g = row(3);
        g.nodes.at("P4") = {flat::Node::Splice, {8, 8}};
        for (int i = 0; i < 4; ++i) {
            const auto p = "J" + std::to_string(i + 1);
            plug(g, p, 40, 23);
            connect(g, p, "P4", p, 85 + 13 * i, 90);
        }
        return g;
    }
    if (index == 3) {
        auto g = row(4);
        connect(g, "return", "T1", "T4", 140, 55);
        return g;
    }
    return row(19);
}

inline constexpr std::array names{"lead", "stubs", "fan", "loop", "bank"};

inline bool fullRow(const flat::Layout& layout) {
    if (layout.positions.size() != 299 || layout.lines.size() != 298) return false;
    for (const auto& line : layout.lines) {
        if (line.points.size() != 2 || std::abs((line.points[1] - line.points[0]).norm() - line.length) > 0.001) {
            return false;
        }
    }
    return true;
}

} // namespace bl::trial
