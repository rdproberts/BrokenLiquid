#include "electrical/PageEdit.h"

#include "planar/Area.h"

#include <algorithm>

namespace bl::electrical {
namespace {

// Calls visit(list) for each kind of thing.
template <class P, class F> void forLists(P& page, F&& visit) {
    visit(page.symbols);
    visit(page.lines);
    visit(page.junctions);
    visit(page.labels);
    visit(page.supplies);
    visit(page.openMarks);
    visit(page.uses);
    visit(page.tables);
}

void put(PlacedSymbol& s, const Pose& by) { s.pose = by.apply(s.pose); }
void put(Supply& s, const Pose& by) { s.pose = by.apply(s.pose); }
void put(Line& l, const Pose& by) { l.from = by.apply(l.from), l.to = by.apply(l.to); }
void put(Junction& j, const Pose& by) { j.at = by.apply(j.at); }
void put(PageTable& t, const Pose& by) { t.at = by.apply(t.at); }
void put(OpenMark& m, const Pose& by) { m.at = by.apply(m.at); }
void put(Label& l, const Pose& by) {
    const Pose turned = by.apply(Pose{l.at, l.turns});
    l.at = turned.at, l.turns = turned.turns;
}
void put(BlockUse& u, const Pose& by) {
    const Point one = by.apply(u.at), two = by.apply(u.at + u.size);
    const Point low{std::min(one.x, two.x), std::min(one.y, two.y)};
    for (BlockPin& pin : u.pins) {
        pin.at = by.apply(u.at + pin.at) - low;
    }
    u.at = low;
    u.size = {std::abs(two.x - one.x), std::abs(two.y - one.y)};
}

std::int64_t onGrid(std::int64_t v) {
    const std::int64_t half = kGrid / 2;
    return (v >= 0 ? (v + half) / kGrid : -((-v + half) / kGrid)) * kGrid;
}

} // namespace

QSet<QUuid> idsOn(const Page& page) {
    QSet<QUuid> ids;
    forLists(page, [&](const auto& list) {
        for (const auto& thing : list) {
            ids.insert(thing.id);
        }
    });
    return ids;
}

Page only(Page page, const QSet<QUuid>& ids) {
    forLists(page, [&](auto& list) { list.removeIf([&](const auto& thing) { return !ids.contains(thing.id); }); });
    return page;
}

bool remove(Page& page, const QSet<QUuid>& ids) {
    bool any = false;
    forLists(page, [&](auto& list) {
        const auto wanted = [&](const auto& thing) { return ids.contains(thing.id); };
        if (std::ranges::any_of(std::as_const(list), wanted)) { // or the list is copied for nothing
            list.removeIf(wanted);
            any = true;
        }
    });
    return any;
}

bool transform(Page& page, const QSet<QUuid>& ids, const Pose& by) {
    bool any = false;
    forLists(page, [&](auto& list) {
        for (qsizetype i = 0; i < list.size(); ++i) {
            if (ids.contains(list.at(i).id)) {
                put(list[i], by);
                any = true;
            }
        }
    });
    return any;
}

Point middleOf(const Page& page, const QSet<QUuid>& ids, const PinsOf& pinsOf) {
    planar::Bounds all;
    int count = 0;
    const auto add = [&](Point p) { all.add(p); };
    const Page part = only(page, ids);
    forLists(part, [&](const auto& list) { count += static_cast<int>(list.size()); });
    for (const PlacedSymbol& s : part.symbols) {
        if (count == 1) {
            return s.pose.at;
        }
        add(s.pose.at);
        for (const Pin& pin : pinsOf(s)) {
            add(s.pose.apply(pin.at));
        }
    }
    for (const Line& l : part.lines) {
        add(l.from), add(l.to);
    }
    for (const Junction& j : part.junctions) {
        add(j.at);
    }
    for (const Label& l : part.labels) {
        add(l.at);
    }
    for (const Supply& s : part.supplies) {
        add(s.pose.at);
    }
    for (const OpenMark& m : part.openMarks) {
        add(m.at);
    }
    for (const BlockUse& u : part.uses) {
        add(u.at), add(u.at + u.size);
    }
    for (const PageTable& t : part.tables) {
        add(t.at);
    }
    if (all.empty()) {
        return {};
    }
    // The real middle can lie between points of the grid. Turned about the point taken for it, it ends up beside that point
    // on another side, and has to lead to the same point again: or things would wander while they are turned round and round.
    const auto below = [](std::int64_t v) { return v >= 0 ? v / kGrid : -((kGrid - 1 - v) / kGrid); };
    const std::int64_t x = all.low.x + all.high.x, y = all.low.y + all.high.y; // twice the middle
    std::int64_t column = below(x / 2), row = below(y / 2);
    const bool besideX = x != 2 * column * kGrid, besideY = y != 2 * row * kGrid;
    if (besideX && besideY) {
        column += column & 1, row += row & 1;
    } else if ((besideX || besideY) && ((column + row) & 1)) {
        (besideX ? column : row) += 1;
    }
    return {column * kGrid, row * kGrid};
}

void renew(Page& page, QHash<QUuid, QUuid>* ids) {
    forLists(page, [&](auto& list) {
        for (auto& thing : list) {
            const QUuid id = QUuid::createUuid();
            if (ids) {
                ids->insert(thing.id, id);
            }
            thing.id = id;
        }
    });
}

} // namespace bl::electrical
