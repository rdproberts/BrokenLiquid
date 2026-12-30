#pragma once

#include "board/Layout.h"
#include "board/read/BoardFile.h"
#include "board/read/Parts.h"

#include <QObject>
#include <numbers>

namespace bl::board::read::detail {
using E = Expression;
inline bool is(const E& e, std::string_view key) {
    return e.kind == E::List && e.value == key;
}
inline const E* get(const E& e, std::string_view key) {
    for (const auto& c : e.children)
        if (is(c, key))
            return &c;
    return nullptr;
}
inline const E& need(const E& e, std::string_view key) {
    if (auto* c = get(e, key))
        return *c;
    throw Error(e.where, "Missing " + std::string(key) + ".");
}
inline bool has(const E& e, size_t i = 0) {
    return i < e.children.size() && e.children[i].kind != E::List;
}
inline const E& arg(const E& e, size_t i = 0) {
    if (!has(e, i))
        throw Error(e.where, "Missing value in " + e.value + ".");
    return e.children[i];
}
inline QString word(const E& e, size_t i = 0) {
    return QString::fromStdString(arg(e, i).value);
}
inline QString text(const E& e, std::string_view key) {
    const auto* v = get(e, key);
    return v ? word(*v) : QString{};
}
inline double number(const E& e, size_t i = 0) {
    const auto n = arg(e, i).number();
    if (std::abs(n) > 360000)
        throw Error(e.where, "Number outside the reading range.");
    return n;
}
inline Length mm(const E& e, size_t i = 0) {
    auto n = number(e, i);
    if (std::abs(n) > 500)
        throw Error(e.where, "Outside the footprint or symbol limits.");
    return planar::fromMm(n);
}
inline Point point(const E& e, bool flip = true) {
    return {mm(e), mm(e, 1) * (flip ? -1 : 1)};
}
inline drawing::P2 paper(Point p) {
    return {planar::toMm(p.x), planar::toMm(p.y)};
}
inline bool hidden(const E& e) {
    if (auto* hide = get(e, "hide"))
        return !has(*hide) || word(*hide) != "no";
    for (const auto& c : e.children)
        if (c.kind == E::Word && c.value == "hide")
            return true;
    return false;
}
inline bool filled(const E& e) {
    const auto* f = get(e, "fill");
    if (!f)
        return false;
    const auto type = has(*f) ? word(*f) : text(*f, "type");
    return type == "solid" || type == "yes" || type == "outline";
}
inline constexpr double rad = std::numbers::pi / 180.0;
drawing::Curve2 arc(const E& e, bool flip);
std::vector<drawing::P2> linePoints(const E& e, bool flip);
struct Candidate {
    Imported imported;
    QString footprint;
};
QList<Candidate> symbols(const E& root);
Imported footprint(const E& root, const QMap<QString, QByteArray>& models);
} // namespace bl::board::read::detail
