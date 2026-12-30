#include "board/AreaEdit.h"

#include "board/Design.h"
#include "board/LayoutLook.h"
#include "planar/Neighbours.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <complex>

namespace bl::board {
namespace {

using Complex = std::complex<double>;
Complex plane(Point p) { return {static_cast<double>(p.x), static_cast<double>(p.y)}; }
Point point(Complex c) { return {std::llround(c.real()), std::llround(c.imag())}; }

int next(const Contour& contour, int corner) { return (corner + 1) % static_cast<int>(contour.size()); }

std::vector<Point> wayOf(const Contour& contour, int side) {
    Track way{.from = contour[side], .to = contour[next(contour, side)]};
    if (const auto over = contour.bends.constFind(side); over != contour.bends.cend()) way.over = *over;
    return along(way);
}

// The numbers of the sides from this one on become others.
void shift(Contour& contour, int from, int by) {
    QMap<int, Point> bends;
    for (const auto& [side, over] : contour.bends.asKeyValueRange()) bends.insert(side < from ? side : side + by, over);
    contour.bends = std::move(bends);
}

} // namespace

QString whyNot(const Contour& contour) {
    if (contour.size() < (contour.bends.isEmpty() ? 3 : 2)) {
        return QObject::tr("An outline needs at least three corners, or two and an arc.");
    }
    if (std::ranges::any_of(along(contour), [](Point p) { return std::max(std::abs(p.x), std::abs(p.y)) > kBoardLimit; })) {
        return QObject::tr("That goes too far out: a board is at most %1 mm from the middle of its space.").arg(planar::toMm(kBoardLimit));
    }
    return areaOf(contour).empty() ? QObject::tr("There is nothing inside this outline.") : QString();
}

Point middleOf(const Contour& contour, int side) {
    const std::vector<Point> way = wayOf(contour, side);
    if (way.size() % 2) {
        return way[way.size() / 2];
    }
    const Point a = way[way.size() / 2 - 1], b = way[way.size() / 2];
    return {(a.x + b.x) / 2, (a.y + b.y) / 2};
}

OnSide nearestOn(const Contour& contour, int side, Point to) {
    const std::vector<Point> way = wayOf(contour, side);
    OnSide best{way.front(), std::abs(plane(to) - plane(way.front()))};
    for (std::size_t i = 1; i < way.size(); ++i) {
        const Complex a = plane(way[i - 1]), along = plane(way[i]) - a, there = plane(to) - a;
        const double length = std::norm(along);
        const double t = length > 0 ? std::clamp((there * std::conj(along)).real() / length, 0.0, 1.0) : 0.0;
        if (const double distance = std::abs(there - t * along); distance < best.distance) {
            best = {point(a + t * along), distance};
        }
    }
    return best;
}

Contour withCornerAt(Contour contour, int corner, Point to) {
    const Contour before = contour;
    contour[corner] = to;
    const int previous = (corner + static_cast<int>(contour.size()) - 1) % static_cast<int>(contour.size());
    for (const int side : {previous, corner}) {
        const auto over = contour.bends.find(side);
        const Complex from = plane(before[side]), way = plane(before[next(before, side)]) - from;
        if (over != contour.bends.end() && std::abs(way) > 0) {
            const Complex start = plane(contour[side]);
            *over = point(start + (plane(before.bends[side]) - from) / way * (plane(contour[next(contour, side)]) - start));
        }
    }
    return contour;
}

Contour withNewCorner(Contour contour, int side, Point near) {
    const std::vector<Point> way = wayOf(contour, side);
    const std::size_t last = way.size() - 1;
    // Of the corners of the arc's polygon, `before` come before the new one, and `after` is the first behind it.
    Point at = nearestOn(contour, side, near).at;
    std::size_t before = 0, after = 1;
    if (last > 1 && (at == way.front() || at == way.back())) { // an arc has no corner twice
        before = at == way.front() ? 0 : last - 2;
        at = way[before + 1];
        after = before + 2;
    } else {
        double best = 1e300;
        for (std::size_t i = 0; i < last; ++i) {
            if (const double off = planar::distance(planar::Line{way[i], way[i + 1], 0}, planar::Circle{at, 0}).nm; off < best) {
                best = off;
                before = i, after = i + 1;
            }
        }
    }
    contour.bends.remove(side);
    shift(contour, side + 1, 1);
    contour.insert(side + 1, at);
    if (before > 0 && way[(before + 1) / 2] != at) contour.bends.insert(side, way[(before + 1) / 2]);
    if (after < last && way[(after + last) / 2] != at) contour.bends.insert(side + 1, way[(after + last) / 2]);
    return contour;
}

Contour withoutCorner(Contour contour, int corner) {
    const int count = static_cast<int>(contour.size()), previous = (corner + count - 1) % count;
    contour.bends.remove(previous);
    contour.bends.remove(corner);
    contour.removeAt(corner);
    shift(contour, corner, -1);
    return contour;
}

Contour withArc(Contour contour, int side, Point over, Length flat) {
    const Complex a = plane(contour[side]), way = plane(contour[next(contour, side)]) - a, there = plane(over) - a;
    const double length = std::abs(way);
    const double off = length > 0 ? std::abs((there * std::conj(way)).imag()) / length : std::abs(there);
    if (off <= static_cast<double>(std::max<Length>(flat, 1'000))) { // an arc of a thousandth of a millimetre is a line
        contour.bends.remove(side);
    } else {
        contour.bends.insert(side, over);
    }
    return contour;
}

Point inSteps(Point from, Point to) {
    const Point way = to - from;
    const Length x = std::abs(way.x), y = std::abs(way.y);
    if (static_cast<double>(std::min(x, y)) < std::sqrt(0.5) / (1.0 + std::sqrt(0.5)) * static_cast<double>(std::max(x, y))) { // tan 22.5
        return x > y ? Point{to.x, from.y} : Point{from.x, to.y};
    }
    const Length both = std::max(x, y); // and so on the grid, when the places are
    return from + Point{way.x < 0 ? -both : both, way.y < 0 ? -both : both};
}

QList<QUuid> copyArea(Design& design, const QUuid& area, const QList<Layer>& to) {
    QList<QUuid> made;
    const CopperArea* of = design.layout.areas.find(area);
    if (!of) {
        return made;
    }
    const CopperArea original = *of;
    for (const Layer& layer : to) {
        const bool there = std::ranges::any_of(design.layout.areas, [&](const CopperArea& a) {
            return a.layer == layer && a.net == original.net && a.fromEdge == original.fromEdge && a.outline == original.outline && a.cuts == original.cuts;
        });
        if (!there) {
            CopperArea copy = original;
            copy.id = QUuid::createUuid();
            copy.layer = layer;
            copy.locked = false;
            made << copy.id;
            design.layout.areas.put(std::move(copy));
        }
    }
    return made;
}

QString nameOf(const Design& design, const CopperArea& area) {
    const QList<Net>& nets = design.circuit.nets;
    const auto net = std::ranges::find(nets, area.net, &Net::id);
    return QObject::tr("%1 on %2").arg(net == nets.end() ? QObject::tr("No net") : net->name, titleOf(sceneLayer(area.layer)));
}

} // namespace bl::board
