#include "board/ModelFootprint.h"

#include <QObject>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {
using planar::fromMm;
using planar::toMm;

[[noreturn]] void stop(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

gp_Pnt place(const SeatPoint& p) {
    return {p[0], p[1], p[2]};
}
Point xy(gp_Pnt p) {
    return {fromMm(p.X()), fromMm(p.Y())};
}

LandRules::Goals solderRoom(const BodySeat& seat, const LandRules& rules) {
    double pitch = 1e9; // close leads get no room at their sides
    for (int i = 0; i < seat.pins.size(); ++i)
        for (int j = 0; j < i; ++j)
            if (seat.pins[i].flat && seat.pins[j].flat)
                pitch = std::min(pitch, place(seat.pins[i].at).Distance(place(seat.pins[j].at)));
    return rules.goals[pitch <= rules.finePitch ? LandRules::FineGull : LandRules::Gull][seat.density];
}

Pad padFor(const SeatPin& pin, const gp_Trsf& pose, const LandRules& rules, const LandRules::Goals& goals, int density) {
    Pad pad{.number = pin.number, .at = xy(place(pin.at).Transformed(pose))};
    if (pin.flat) {
        const auto along = gp_Dir(pin.along[0], pin.along[1], pin.along[2]).Transformed(pose);
        // Nothing tells which end of the face is its toe, so both get the greater room.
        const auto extra = std::max(goals.toe, goals.heel);
        pad.size = {fromMm(pin.length + 2 * extra), fromMm(pin.width + 2 * goals.side)};
        pad.angle = std::atan2(along.Y(), along.X()) * 180 / std::numbers::pi;
        return pad;
    }
    const double width = pin.round ? pin.width : std::hypot(pin.width, pin.length);
    const Length hole = fromMm(width + rules.holeRoom[size_t(density)]);
    const Length size = hole + (pin.peg ? 0 : 2 * fromMm(rules.ring[size_t(density)]));
    pad.size = {size, size};
    pad.shape = PadShape::Circle;
    pad.hole = Hole{hole, hole, !pin.peg};
    pad.hasPaste = false;
    return pad;
}

// A line on the board without the pieces that come too near to pads.
void addClear(Footprint& f, Point a, Point b, Length width, const std::vector<planar::Area>& taken) {
    std::vector<double> cuts{0, 1};
    const double dx = double(b.x - a.x), dy = double(b.y - a.y), length = std::hypot(dx, dy);
    const Point low{std::min(a.x, b.x), std::min(a.y, b.y)}, high{std::max(a.x, b.x), std::max(a.y, b.y)};
    std::vector<const planar::Area*> near;
    for (const auto& area : taken) {
        const auto box = area.bounds();
        if (box.low.x > high.x || box.high.x < low.x || box.low.y > high.y || box.high.y < low.y)
            continue;
        near.push_back(&area);
        for (const auto& ring : area.rings()) {
            Point p = ring.back();
            for (const Point q : ring) {
                const double ex = double(q.x - p.x), ey = double(q.y - p.y), cross = dx * ey - dy * ex;
                if (cross != 0) {
                    const double px = double(p.x - a.x), py = double(p.y - a.y);
                    const double t = (px * ey - py * ex) / cross, s = (px * dy - py * dx) / cross;
                    if (t > 0 && t < 1 && s >= 0 && s <= 1)
                        cuts.push_back(t);
                }
                p = q;
            }
        }
    }
    std::ranges::sort(cuts);
    const auto at = [&](double t) { return a + Point{std::llround(dx * t), std::llround(dy * t)}; };
    std::optional<double> from; // pieces beside each other are one line
    const auto end = [&](double to) {
        if (from && (to - *from) * length >= fromMm(near.empty() ? 0.0 : 0.2))
            f.prints.append(Print{{LayerKind::Silkscreen}, PrintLine{at(*from), at(to), width}});
        from.reset();
    };
    for (size_t i = 0; i + 1 < cuts.size(); ++i) {
        const auto middle = at((cuts[i] + cuts[i + 1]) / 2);
        if (std::ranges::any_of(near, [&](const auto* area) { return area->contains(middle); }))
            end(cuts[i]);
        else if (!from)
            from = cuts[i];
    }
    end(1);
}

// How far the outline reaches from a point, in one of the four directions.
double reach(const planar::Ring& outline, Point from, Point way) {
    double most = 0;
    Point p = outline.back();
    for (const Point q : outline) {
        const auto side = [&](Point c) { return double(c.x - from.x) * way.y - double(c.y - from.y) * way.x; };
        const auto ahead = [&](Point c) { return double(c.x - from.x) * way.x + double(c.y - from.y) * way.y; };
        const double a = side(p), b = side(q);
        if ((a <= 0 && b >= 0) || (a >= 0 && b <= 0))
            most = std::max(most, a == b ? std::max(ahead(p), ahead(q)) : ahead(p) + (ahead(q) - ahead(p)) * a / (a - b));
        p = q;
    }
    return most;
}

// A dot next to pin 1, where the body does not hide it.
void markPinOne(Footprint& f, const planar::Ring& outline, const LandRules& rules) {
    const auto found = std::ranges::find(f.pads, QStringLiteral("1"), &Pad::number);
    const Pad& pad = found == f.pads.end() ? f.pads.first() : *found;
    const Length radius = fromMm(printed::kDot / 2), gap = fromMm(rules.printGap);
    const auto copper = copperOf(pad).bounds();
    std::optional<std::pair<double, Point>> best;
    for (const Point way : {Point{-1, 0}, Point{0, 1}, Point{0, -1}, Point{1, 0}}) {
        const Length own = way.x ? (copper.high.x - copper.low.x) / 2 : (copper.high.y - copper.low.y) / 2;
        const double away = std::max(double(own + gap + radius),
                                     reach(outline, pad.at, way) + double(fromMm(rules.printWidth + 0.1) + radius));
        const Point at = pad.at + Point{way.x * std::llround(away), way.y * std::llround(away)};
        const auto dot = planar::Area::circle(at, radius);
        if ((!best || away < best->first) && std::ranges::none_of(f.pads, [&](const Pad& p) {
                return dot.distance(p.hole ? holeOf(p) : copperOf(p)) < gap || dot.distance(copperOf(p)) < gap;
            }))
            best = {away, at};
    }
    f.pinOne.reset();
    if (best) {
        f.pinOne = best->second;
        f.prints.append(Print{{LayerKind::Silkscreen}, PrintLine{best->second, best->second, 2 * radius}});
    }
}

} // namespace

planar::Ring envelope(planar::Ring pts) {
    // Recesses in the housing shall not invite another component into its courtyard.
    std::ranges::sort(pts);
    pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    planar::Ring hull;
    for (int pass = 0; pass < 2; ++pass) {
        const auto start = hull.size();
        for (auto p : pts) {
            while (hull.size() >= start + 2) {
                auto u = hull.back() - hull[hull.size() - 2], v = p - hull.back();
                if (double(u.x) * v.y > double(u.y) * v.x)
                    break;
                hull.pop_back();
            }
            hull.push_back(p);
        }
        if (!hull.empty())
            hull.pop_back();
        std::ranges::reverse(pts);
    }
    if (hull.size() < 3)
        stop(QObject::tr("The model has no outline on this plane."));
    return hull;
}

void drawLands(Footprint& f) {
    const auto& seat = *f.seat;
    const auto pose = poseOf(f.body);
    const LandRules rules;
    const auto goals = solderRoom(seat, rules);
    planar::Ring outline;
    for (const auto& p : seat.shadow)
        outline.push_back(xy(place(p).Transformed(pose)));
    outline = envelope(std::move(outline));

    f.pads.clear();
    f.shared.clear();
    f.prints.clear();
    auto taken = outline;
    std::vector<planar::Area> clear;
    const Length line = fromMm(rules.printWidth), note = fromMm(printed::kNoteWidth);
    for (const auto& pin : seat.pins) {
        const auto& pad = f.pads.emplaceBack(padFor(pin, pose, rules, goals, seat.density));
        const auto area = pin.peg ? holeOf(pad) : copperOf(pad);
        const auto box = area.bounds();
        taken.insert(taken.end(), {box.low, box.high, {box.low.x, box.high.y}, {box.high.x, box.low.y}});
        clear.push_back(area.offset(fromMm(rules.printGap) + line / 2));
    }
    const auto room = fromMm(std::max(goals.courtyard, rules.goals[LandRules::InHole][size_t(seat.density)].courtyard));
    const auto yard = planar::Area(envelope(std::move(taken))).offset(room, planar::Corner::Square);
    if (yard.empty())
        stop(QObject::tr("The projected model needs a larger courtyard."));
    const auto& ring = yard.rings().front();
    f.courtyard = QList<Point>(ring.begin(), ring.end());

    const auto round = planar::Area(outline).offset(line / 2, planar::Corner::Square);
    const auto& edge = round.empty() ? outline : round.rings().front();
    for (size_t i = 0; i < edge.size(); ++i)
        addClear(f, edge[i], edge[(i + 1) % edge.size()], line, clear);
    markPinOne(f, edge, rules);
    for (size_t i = 0; i < outline.size(); ++i)
        f.prints.append(Print{{LayerKind::Notes}, PrintLine{outline[i], outline[(i + 1) % outline.size()], note}});

    planar::Bounds box;
    for (const Point p : f.courtyard)
        box.add(p);
    const Length middle = (box.low.x + box.high.x) / 2, height = fromMm(printed::kTextHeight);
    const Length beside = fromMm(0.2 + 0.5 * (printed::kTextHeight + printed::kTextWidth));
    const Length top = std::max(box.high.y, f.pinOne ? f.pinOne->y + fromMm(printed::kDot / 2) : box.high.y);
    const auto words = [&](LayerKind on, Length y, const QString& what) {
        f.prints.append(Print{{on}, PrintText{{middle, y}, what, height, fromMm(printed::kTextWidth)}});
    };
    words(LayerKind::Silkscreen, top + beside, QStringLiteral("{reference}"));
    words(LayerKind::Notes, (box.low.y + box.high.y) / 2, QStringLiteral("{reference}"));
    words(LayerKind::Notes, box.low.y - beside, QStringLiteral("{value}"));
}

} // namespace bl::board
