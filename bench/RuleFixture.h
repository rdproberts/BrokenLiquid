#pragma once

#include "board/Circuit.h"

namespace bl::bench {

struct RuleFixture {
    board::Circuit circuit;
    board::Rules rules = board::startingRules();

    RuleFixture() {
        auto& c = circuit.classes;
        c.list[1].patterns = {QStringLiteral("V*")};
        c.list[2].patterns = {QStringLiteral("CLK*")};
        for (int i = 0; i < 2000; ++i) {
            circuit.nets.append(board::Net{QUuid::createUuid(), QStringLiteral("%1%2").arg(i % 2 ? "V" : "CLK").arg(i)});
        }
        rules.set({"supply", "fast", board::Layer{}}, {{board::Rule::Clearance, 400'000}});
    }

    planar::Length pairs() const {
        board::RuleLookup lookup(rules, circuit);
        planar::Length sum = 0;
        for (int i = 0; i < 100'000; ++i) {
            const auto& a = circuit.nets[i % 2000];
            const auto& b = circuit.nets[(i + 1) % 2000];
            const board::Layer layer{board::LayerKind::Copper, i % 2 != 0};
            sum += lookup.find(board::Rule::Clearance, layer, a.id, b.id)->value;
        }
        return sum;
    }
};

} // namespace bl::bench
