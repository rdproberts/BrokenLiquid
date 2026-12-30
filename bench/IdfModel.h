#pragma once

#include "board/BoardExchange.h"
#include "board/read/Idf.h"

#include <random>

namespace bl::bench {

// Deterministic exchange fixtures. Dimensions describe the synthetic load only.
inline board::idf::Design idfModel(unsigned seed, int count) {
    using board::idf::Design;
    using board::idf::Length;
    using board::idf::Owner;
    using board::idf::Point;
    using board::idf::Side;
    using board::idf::Status;
    using board::idf::Unit;
    std::mt19937 rng(seed);
    const auto unit = [&] { return rng() % 2 ? Unit::Mm : Unit::Thou; };
    const auto length = [&]() -> Length { return 1 + rng() % 500'000; };
    Design d;
    auto& b = d.board;
    b.name = "Load " + std::to_string(seed);
    b.unit = unit();
    b.thickness = 1'000'000 + length();
    const auto x = 160'000'000 + length(), y = 150'000'000 + length();
    b.outline.push_back({0, {{{0, 0}}, {{x, 0}}, {{x, y}, 90}, {{0, y}}, {{0, 0}, -15}}});
    b.outline.push_back({1, {{{x - 2'000'000, y / 2}}, {{x - 1'000'000, y / 2}, 360}}});
    board::idf::Component c;
    c.unit = unit();
    c.package = "Plug";
    c.part = "Small";
    c.height = length();
    c.outline = {0, {{{0, 0}}, {{length(), 0}, 360}}};
    d.library.components.push_back(c);
    for (int i = 0; i < count; ++i) {
        const Point p{25'000'000 + (i % 25) * 5'000'000 + length(), 6'000'000 + (i / 25) * 7'000'000 + length()};
        const auto ref = "J" + std::to_string(i + 1);
        const auto side = rng() % 2 ? Side::Top : Side::Bottom;
        const auto status = static_cast<Status>(rng() % 4);
        const auto angle = (static_cast<int>(rng() % 36000) - 18000) / 100.0;
        b.placements.push_back({c.package, c.part, ref, p, length(), angle, side, status});
        b.holes.push_back({length(), p, true, ref, "PIN", Owner::Electrical});
    }
    return d;
}

inline doc::BoardShape exchangeOutline() {
    doc::BoardShape result;
    result.link.emplace();
    board::readIdf(result, board::idf::write(idfModel(140, 500)), {});
    return result;
}

inline bool outlineWritten(const QByteArray& data) {
    return data.count("\nCIRCLE\r\n") == 500 && data.count("\nARC\r\n") == 4 &&
           data.contains("CUTOUTS") && data.contains("KEEP_OUTS");
}

} // namespace bl::bench
