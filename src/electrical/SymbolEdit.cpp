#include "electrical/SymbolEdit.h"

#include "sketch/Dxf.h"
#include "sketch/Geometry.h"
#include "sketch/Svg.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::electrical {
namespace {

using drawing::P2;
using drawing::Curve2;
constexpr double tau = 2 * std::numbers::pi;

P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }
Point nm(P2 p) { return {planar::fromMm(p.x), planar::fromMm(p.y)}; }

Side rotated(Side side, Edit edit) {
    constexpr Side turns[]{Side::Bottom, Side::Top, Side::Left, Side::Right};
    if (edit == Edit::Turn) return turns[int(side)];
    if (edit == Edit::Mirror && side == Side::Left) return Side::Right;
    if (edit == Edit::Mirror && side == Side::Right) return Side::Left;
    return side;
}

struct Change {
    Edit edit;
    P2 origin, by;
    P2 operator()(P2 p) const {
        auto d = p - origin;
        if (edit == Edit::Turn) return origin + P2{-d.y, d.x};
        if (edit == Edit::Mirror) return origin + P2{-d.x, d.y};
        return p + by;
    }

    void shape(SymbolShape& s) const {
        if (auto* text = std::get_if<drawing::Label>(&s.shape)) {
            text->at = (*this)(text->at);
        } else if (auto* poly = std::get_if<std::vector<P2>>(&s.shape)) {
            for (auto& p : *poly) p = (*this)(p);
        } else {
            auto& c = std::get<Curve2>(s.shape);
            if (c.type == Curve2::Type::Arc) {
                auto centre = (*this)(c.center);
                const auto d = (*this)(edit == Edit::Mirror ? c.b : c.a) - centre;
                c = Curve2::arc(centre, c.radius, std::atan2(d.y, d.x), c.sweep);
            } else {
                c.a = (*this)(c.a);
                c.b = (*this)(c.b);
                for (auto& p : c.points) p = (*this)(p);
            }
        }
    }
};

} // namespace

void SymbolEdit::apply(Symbol next) {
    past.append(value);
    if (past.size() > 200) past.removeFirst();
    future.clear();
    value = std::move(next);
    unit = std::clamp(unit, 0, std::max(0, int(value.units.size()) - 1));
}

bool SymbolEdit::undo() {
    if (past.empty()) return false;
    future.append(value);
    value = past.takeLast();
    unit = std::max(0, std::min(unit, int(value.units.size()) - 1));
    return true;
}

bool SymbolEdit::redo() {
    if (future.empty()) return false;
    past.append(value);
    value = future.takeLast();
    unit = std::max(0, std::min(unit, int(value.units.size()) - 1));
    return true;
}

std::vector<SymbolShape>& SymbolEdit::shapes(Symbol& symbol) const {
    auto& u = symbol.units[unit];
    // Fork the shared drawing only when the first style-specific edit is made.
    if (u.iec.empty()) u.iec = u.ansi;
    if (u.ansi.empty()) u.ansi = u.iec;
    return style == SymbolStyle::Iec ? u.iec : u.ansi;
}

QList<Pick> SymbolEdit::group(Pick pin) const {
    if (pin.type != Element::Pin) return {};
    const auto& pins = value.units.at(unit).pins;
    const auto& ref = pins.at(pin.index);
    QList<Pick> result;
    for (int i = 0; i < pins.size(); ++i) {
        if (ref.side == pins[i].side && busOf(ref.name) == busOf(pins[i].name)) result.append(Pick{Element::Pin, i});
    }
    return result;
}

Symbol SymbolEdit::changed(QList<Pick> picks, Edit edit, Point by) const {
    Symbol next = value;
    if (picks.empty()) return next;
    auto& u = next.units[unit];
    auto anchor = [&](Pick pick) {
        if (pick.type == Element::Pin) return mm(u.pins[pick.index].at);
        if (pick.type == Element::Field) return u.fields[pick.index].at;
        auto& s = shapes(next).at(pick.index);
        if (auto* text = std::get_if<drawing::Label>(&s.shape)) return text->at;
        if (auto* curve = std::get_if<Curve2>(&s.shape)) return curve->isCircle() ? curve->center : curve->a;
        return std::get<std::vector<P2>>(s.shape).front();
    };
    auto origin = anchor(picks.front());
    if (edit == Edit::Delete) std::ranges::sort(picks, std::greater{}, &Pick::index);
    for (auto pick : picks) {
        Change change{edit, origin, mm(by)};
        if (edit == Edit::AlignX) change.by = {origin.x - anchor(pick).x, 0};
        if (edit == Edit::AlignY) change.by = {0, origin.y - anchor(pick).y};
        const auto update = [&](auto& list, auto adjust) {
            auto it = list.begin() + pick.index;
            if (edit == Edit::Delete) {
                list.erase(it);
            } else if (edit == Edit::Copy) {
                auto copy = *it;
                adjust(copy);
                list.push_back(std::move(copy));
            } else {
                adjust(*it);
            }
        };
        if (pick.type == Element::Shape) {
            update(shapes(next), [&](SymbolShape& shape) { change.shape(shape); });
        } else if (pick.type == Element::Pin) {
            update(u.pins, [&](Pin& pin) {
                pin.at = nm(change(mm(pin.at)));
                pin.side = rotated(pin.side, edit);
            });
        } else {
            update(u.fields, [&](SymbolField& field) { field.at = change(field.at); });
        }
    }
    return next;
}

void SymbolEdit::transform(const QList<Pick>& picks, Edit edit, Point by) {
    if (!picks.empty()) apply(changed(picks, edit, by));
}

Symbol asSupply(Symbol symbol, bool on) {
    symbol.supply = on;
    if (!on || symbol.units.isEmpty()) return symbol;
    auto& u = symbol.units.front();
    if (u.pins.isEmpty()) {
        const drawing::Box2 box = boxOf(u, SymbolStyle::Iec);
        const bool hangs = !box.isEmpty() && box.y0 + box.y1 < 0; // as a ground does
        Pin pin{.number = QStringLiteral("1"), .kind = hangs ? PinKind::Ground : PinKind::PowerInput, .side = hangs ? Side::Top : Side::Bottom};
        const double gap = box.isEmpty() ? 0.0 : hangs ? -box.y1 : box.y0;
        pin.length = std::max<std::int64_t>(0, planar::fromMm(gap));
        u.pins.append(pin);
        u.pinNumbers = u.pinNames = false;
    } else if (const Point off = u.pins.front().at; off != Point{}) {
        const Change change{Edit::Move, {}, mm(Point{-off.x, -off.y})};
        for (auto* drawing : {&u.iec, &u.ansi}) {
            for (SymbolShape& shape : *drawing) change.shape(shape);
        }
        for (Pin& pin : u.pins) pin.at = pin.at - off;
        for (SymbolField& field : u.fields) field.at = change(field.at);
    }
    if (std::ranges::none_of(u.fields, [](const SymbolField& f) { return f.name == QLatin1String("value"); })) {
        drawing::Box2 box = boxOf(u, SymbolStyle::Iec);
        box.add(P2{0, 0});
        const bool hangs = u.pins.front().side == Side::Top;
        u.fields.append({QStringLiteral("value"), {0.0, hangs ? box.y0 - 2.3 : box.y1 + 0.5}});
    }
    return symbol;
}

std::vector<SymbolShape> outlines(const QByteArray& data, bool svg) {
    sketch::Sketch s;
    auto bytes = std::string_view(data.constData(), data.size());
    auto why = svg ? sketch::addSvg(s, bytes).error : sketch::addDxf(s, bytes).error;
    if (!why.empty()) throw std::invalid_argument(why);
    const auto grid = [](double x) { return std::round(x / 2.54) * 2.54; };
    const auto snap = [&](P2 a) { return P2{grid(a.x), grid(a.y)}; };
    std::vector<SymbolShape> result;
    for (const auto& c : s.curves()) {
        if (c.construction) continue;
        if (c.type == sketch::CurveType::Circle || c.type == sketch::CurveType::Arc) {
            auto centre = snap(sketch::centerOf(s, c));
            double radius = grid(sketch::radiusOf(s, c));
            if (radius <= 0) continue;
            auto sweep = c.type == sketch::CurveType::Circle ? tau : sketch::arcSweep(s, c);
            auto start = c.type == sketch::CurveType::Circle ? 0 : sketch::arcStart(s, c);
            result.push_back({Curve2::arc(centre, radius, start, sweep)});
        } else {
            std::vector<P2> points;
            for (auto p : sketch::tessellate(s, c)) {
                auto q = snap(p);
                if (points.empty() || q != points.back()) points.push_back(q);
            }
            if (points.size() > 1) result.push_back({Curve2::polyline(std::move(points))});
        }
    }
    if (result.empty()) throw std::invalid_argument("No outline remains on the 2.54 mm grid.");
    return result;
}

} // namespace bl::electrical
