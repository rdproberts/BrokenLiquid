#include "electrical/PageBuses.h"

#include "electrical/LineIndex.h"

#include <QHash>

#include <algorithm>
#include <cmath>

namespace bl::electrical {
namespace {

const PinsOf kNoPins = [](const PlacedSymbol&) { return std::span<const Pin>(); };

// The buses of a page alone, drawn as wires: whatever is done with wires can be done with them. Things keep their ids.
Page busesOf(const Page& page) {
    Page out;
    for (Line line : page.lines) {
        if (line.bus) {
            line.bus = false;
            out.lines.append(line);
        }
    }
    for (Label label : page.labels) {
        if (isBus(label.text)) {
            label.text = QStringLiteral("bus");
            out.labels.append(label);
        }
    }
    out.junctions = page.junctions;
    for (BlockUse use : page.uses) {
        use.pins.removeIf([](const BlockPin& pin) { return !isBus(pin.name); });
        for (BlockPin& pin : use.pins) {
            pin.name = QStringLiteral("bus");
        }
        if (!use.pins.isEmpty()) {
            out.uses.append(use);
        }
    }
    return out;
}

void putBuses(Page& page, const Page& buses) {
    page.lines.removeIf([](const Line& l) { return l.bus; });
    for (Line line : buses.lines) {
        line.bus = true;
        page.lines.append(line);
    }
    QHash<QUuid, const Label*> now;
    for (const Label& label : buses.labels) {
        now.insert(label.id, &label);
    }
    for (Label& label : page.labels) {
        if (const Label* moved = now.value(label.id)) {
            label.at = moved->at;
            label.turns = moved->turns;
        }
    }
}

bool hasBuses(const Page& page) {
    return std::ranges::any_of(page.lines, &Line::bus) || std::ranges::any_of(page.labels, [](const Label& l) { return isBus(l.text); });
}

bool isStraight(const Line& l) { return l.from.x == l.to.x || l.from.y == l.to.y; }

} // namespace

std::vector<std::pair<int, int>> tapsOf(const Page& page) {
    std::vector<std::pair<int, int>> taps;
    if (std::ranges::none_of(page.lines, &Line::bus)) {
        return taps;
    }
    const LineIndex buses(page.lines, true);
    for (int i = 0; i < page.lines.size(); ++i) {
        const Line& l = page.lines[i];
        if (l.bus) {
            continue;
        }
        for (const Point p : {l.from, l.to}) {
            if (const int bus = buses.at(p); bus >= 0) {
                taps.emplace_back(i, bus);
            }
        }
    }
    return taps;
}

bool onBus(const Page& page, Point at) {
    return std::ranges::any_of(page.lines, [&](const Line& l) { return l.bus && LineIndex::on(l, at); });
}

void addBus(Page& page, const std::vector<Point>& points) {
    Page buses = busesOf(page);
    addWire(buses, points);
    putBuses(page, buses);
}

QStringList busNamesAt(const Page& page, const QUuid& lineOrLabel) {
    const Joints joints = jointsOf(page, kNoPins);
    int piece = -1;
    for (int i = 0; i < page.lines.size(); ++i) {
        if (page.lines[i].id == lineOrLabel && page.lines[i].bus) {
            piece = joints.lines[i];
        }
    }
    for (int i = 0; i < page.labels.size(); ++i) {
        if (page.labels[i].id == lineOrLabel && isBus(page.labels[i].text)) {
            piece = joints.labels[i];
        }
    }
    QStringList names;
    for (int i = 0; i < page.labels.size(); ++i) {
        if (piece >= 0 && isBus(page.labels[i].text) && joints.labels[i] == piece && !names.contains(page.labels[i].text)) {
            names << page.labels[i].text;
        }
    }
    return names;
}

std::optional<BusEntry> busEntry(const Page& page, Point at, Point from, double reach) {
    const Line* nearest = nullptr;
    Point foot;
    for (const Line& l : page.lines) {
        if (!l.bus || l.from == l.to || !isStraight(l)) {
            continue;
        }
        const bool upright = l.from.x == l.to.x;
        const auto grid = [](std::int64_t v) { return std::llround(static_cast<double>(v) / kGrid) * kGrid; };
        const auto [low, high] = std::minmax(l.from, l.to);
        const Point p = upright ? Point{l.from.x, std::clamp<std::int64_t>(grid(at.y), low.y, high.y)}
                                : Point{std::clamp<std::int64_t>(grid(at.x), low.x, high.x), l.from.y};
        if (const double far = std::hypot(double(p.x - at.x), double(p.y - at.y)); far <= reach) {
            reach = far;
            nearest = &l;
            foot = p;
        }
    }
    if (!nearest) {
        return {};
    }
    const bool upright = nearest->from.x == nearest->to.x;
    const std::int64_t side = (upright ? from.x < foot.x : from.y < foot.y) ? -kGrid : kGrid;
    const Point out = foot + (upright ? Point{side, 0} : Point{0, side});
    const Point along = upright ? Point{0, kGrid} : Point{kGrid, 0};
    const LineIndex wires(page.lines, false);
    for (const Point in : {foot + along, foot - along, foot}) { // slanted if the bus is long enough
        if (LineIndex::on(*nearest, in) && wires.at(in) < 0) {
            return BusEntry{out, in};
        }
    }
    return {};
}

Stretched stretchLines(Page& page, const Page& before, const PinsOf& pins, const WireSpace& space, const QSet<QUuid>& ids, const Pose& by,
                       std::optional<Point> grip) {
    if (!hasBuses(before)) {
        return stretchWires(page, before, pins, space, ids, by, grip);
    }
    Page buses = busesOf(page);
    const Page old = busesOf(before);
    const Stretched first = stretchWires(buses, old, kNoPins, space, ids, by, grip);
    if (!first.problem.isEmpty()) {
        return first;
    }

    // The ends of wires on a bus that is dragged: slanted ones go along, others get longer or shorter. What is connected does not
    // depend on it, but it would look so.
    QSet<QUuid> own = ids;
    Pose way = by;
    std::optional<Point> hold = grip;
    std::vector<int> taken;
    for (const auto& [wire, bus] : tapsOf(before)) {
        if (ids.contains(before.lines[bus].id)) {
            taken.push_back(wire);
        }
    }
    const auto line = std::ranges::find_if(before.lines, [&](const Line& l) { return l.bus && ids.size() == 1 && ids.contains(l.id); });
    if (grip && line != before.lines.end()) {
        const auto near = [&](Point p) { return std::abs(grip->x - p.x) + std::abs(grip->y - p.y) < kGrid / 2; };
        own.clear();
        hold.reset();
        if (near(line->from) || near(line->to)) {
            taken.clear();
        }
        // It only goes sideways.
        way.at.x = line->from.y == line->to.y && line->from.x != line->to.x ? 0 : way.at.x;
        way.at.y = line->from.x == line->to.x && line->from.y != line->to.y ? 0 : way.at.y;
    }
    std::map<Point, Point> pulled;
    for (const int wire : taken) {
        const Line& l = before.lines[wire];
        if (!isStraight(l)) {
            own.insert(l.id);
            continue;
        }
        for (const Point p : {l.from, l.to}) {
            if (std::ranges::any_of(before.lines, [&](const Line& bus) { return bus.bus && ids.contains(bus.id) && LineIndex::on(bus, p); })) {
                pulled[p] = way.apply(p);
            }
        }
    }
    Stretched second = stretchWires(page, before, pins, space, own, way, hold, pulled);
    if (!second.problem.isEmpty()) {
        return second;
    }
    putBuses(page, buses);
    second.joins |= first.joins;
    return second;
}

} // namespace bl::electrical
