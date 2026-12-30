#include "bench/SchematicFixture.h"
#include "drawing/Output.h"

#include <QFile>
#include <gtest/gtest.h>
#include <random>

using namespace bl;
using namespace bl::electrical;

namespace {
Point at(int x, int y) {
    return {x * kGrid, y * kGrid};
}

board::Design pairs() {
    auto design = bench::wiredPage();
    design.circuit.components.resize(4);
    auto& page = design.circuit.pages.front();
    page.symbols.resize(4);
    page.lines.resize(2);
    return design;
}
} // namespace

TEST(ElectricalWires, ElbowsGridAndObstacles) {
    EXPECT_EQ(wirePath({}, at(5, 2), {}).at(1), at(5, 0));
    EXPECT_EQ(wirePath({}, at(5, 2), {}, true).at(1), at(0, 2));
    WireSpace room{{{at(2, -2), at(4, 2)}}, {at(3, 2)}};
    const auto path = wirePath({}, at(7, 0), room);
    ASSERT_GE(path.size(), 4u);
    EXPECT_EQ(path.front(), Point{});
    EXPECT_EQ(path.back(), at(7, 0));
    for (size_t i = 1; i < path.size(); ++i) {
        const auto a = path[i - 1], b = path[i];
        EXPECT_TRUE(a.x == b.x || a.y == b.y);
        EXPECT_FALSE(onWire({{}, a, b}, at(3, 2)));
        if (a.y == b.y && std::min(a.x, b.x) < 4 * kGrid && std::max(a.x, b.x) > 2 * kGrid)
            EXPECT_GE(std::abs(a.y), 2 * kGrid);
    }
    EXPECT_TRUE(wirePath({}, at(3, 0), room).empty());
    Page page;
    addWire(page, {{}, at(6, 0)});
    EXPECT_EQ(wireSnap(page, room, at(3, 0) + Point{23000, 1000}, kGrid), at(3, 0));
    EXPECT_EQ(wireSnap(page, room, at(3, 1), 2 * kGrid), at(3, 2));
}

TEST(ElectricalWires, CrossingsBranchesAndOverlap) {
    Page page;
    addWire(page, {at(0, 3), at(8, 3)});
    addWire(page, {at(4, 0), at(4, 6)});
    EXPECT_TRUE(wireDots(page, {}).empty());
    EXPECT_EQ(jointsOf(page, {}).wires.size(), 2u);
    page.junctions.append({QUuid::createUuid(), at(4, 3)});
    EXPECT_EQ(wireDots(page, {}).size(), 1u);
    EXPECT_EQ(jointsOf(page, {}).wires.size(), 1u);
    page.junctions.clear();
    addWire(page, {at(6, 0), at(6, 3)});
    addWire(page, {at(8, 3), at(6, 3)});
    EXPECT_EQ(wireDots(page, {}).size(), 1u);
    EXPECT_EQ(page.lines.size(), 4);
    const auto id = page.lines.first().id;
    ASSERT_TRUE(splitWireAt(page, id, at(1, 3)));
    EXPECT_FALSE(joinWires(page, {id, page.lines[1].id}));
    EXPECT_TRUE(joinWires(page, {id, page.lines.last().id}));
    EXPECT_EQ(page.lines.size(), 4);
    EXPECT_TRUE(remove(page, {id}));
    EXPECT_TRUE(wireDots(page, {}).empty());
}

// A dot says that wires meet. A name on one wire is no such place, one where two cross is.
TEST(ElectricalWires, NamesAreNoJoints) {
    Page page;
    addWire(page, {at(0, 3), at(8, 3)});
    WireSpace space{.pins = {at(2, 3)}, .names = {at(2, 3)}};
    EXPECT_TRUE(wireDots(page, space).empty());
    addWire(page, {at(4, 0), at(4, 6)});
    EXPECT_TRUE(wireDots(page, space).empty());
    space = {.pins = {at(4, 3)}, .names = {at(4, 3)}};
    EXPECT_EQ(wireDots(page, space).count(at(4, 3)), 1u);
    space = {.pins = {at(2, 3)}}; // a pin in the middle of a wire
    EXPECT_EQ(wireDots(page, space).count(at(2, 3)), 1u);
}

TEST(BoardWires, MoveSegmentCornerEndAndUndo) {
    board::BoardDocument doc("Pairs", pairs());
    const auto before = doc.circuit();
    const auto wire = before.pages.first().lines.first();
    const auto move = [&](QUuid id, Point grip, Point by) {
        electrical::Stretched how;
        return doc.transact("Drag", [&](auto& d) {
            return board::moveWired(d, before.pages.first().id, {id}, {by}, how, grip);
        });
    };
    ASSERT_TRUE(move(wire.id, at(16, 12), at(2, 2)));
    const auto& page = doc.circuit().pages.first();
    ASSERT_EQ(page.lines.size(), 4);
    EXPECT_EQ(before.nets, doc.circuit().nets);
    const auto corner = wire.from + at(0, 2);
    ASSERT_TRUE(move(wire.id, corner, at(1, 1)));
    EXPECT_EQ(before.nets, doc.circuit().nets);
    doc.undo();
    doc.undo();
    EXPECT_EQ(doc.circuit().pages, before.pages);
    ASSERT_TRUE(move(wire.id, wire.from, at(0, 1)));
    EXPECT_EQ(doc.circuit().pages.front().lines.size(), 4);
    EXPECT_EQ(doc.circuit().nets, before.nets);
}

TEST(BoardWires, RepeatedMovesKeepTheNetsOrLeaveEverythingAlone) {
    auto d = pairs();
    board::settle(d);
    const auto nets = d.circuit.nets;
    std::mt19937 random(148263);
    int accepted = 0, met = 0;
    for (int i = 0; i < 2000; ++i) {
        const auto page = d.circuit.pages.first();
        const auto& s = page.symbols.at(random() % 2);
        const auto dest = i % 10 == 0
                              ? page.symbols[2].pose.at
                              : at((s.part == page.symbols.first().part ? 10 : 25) + int(random() % 7) - 3,
                                   12 + int(random() % 9) - 4);
        electrical::Stretched how;
        if (!board::moveWired(d, page.id, {s.id}, {dest - s.pose.at}, how)) {
            ASSERT_FALSE(how.problem.isEmpty());
            ASSERT_EQ(page, d.circuit.pages.first());
            continue;
        }
        if (how.joins) { // open pins came to a net, which has all it had before
            ++met;
            board::settle(d);
            ASSERT_EQ(nets.size(), d.circuit.nets.size()) << i;
            for (const auto& net : nets) {
                const auto now = std::ranges::find(d.circuit.nets, net.id, &board::Net::id);
                ASSERT_NE(now, d.circuit.nets.end());
                ASSERT_TRUE(std::ranges::all_of(net.pins, [&](const auto& pin) { return now->pins.contains(pin); }));
            }
            d.circuit.pages.first() = page;
            board::settle(d);
            continue;
        }
        ++accepted;
        board::settle(d);
        ASSERT_EQ(nets, d.circuit.nets) << i;
        for (const Line& l : d.circuit.pages.first().lines)
            ASSERT_TRUE(l.from.x == l.to.x || l.from.y == l.to.y);
    }
    EXPECT_EQ(accepted + met + 200, 2000 + met); // refused: a part onto another, every tenth time
    EXPECT_GT(met, 50);
}

TEST(BoardWires, PageHighlightsUseTheCircuitAndMatchTheSheet) {
    auto d = pairs();
    auto& p = d.circuit.pages.front();
    p.labels.append({.id = QUuid::createUuid(), .at = at(14, 12), .text = "OUT"});
    addWire(p, {at(18, 12), at(18, 24), at(40, 24)});
    addWire(p, {at(20, 20), at(20, 30)});
    const auto a = p.lines.first().id;
    board::addPage(d, "Output");
    auto& other = d.circuit.pages.back();
    addWire(other, {at(2, 2), at(9, 2)});
    other.labels.append({.id = QUuid::createUuid(), .at = at(2, 2), .text = "OUT"});
    const auto b = other.lines.first().id;
    const auto drawn = board::settle(d);
    ASSERT_TRUE(drawn.wireNets.contains(a));
    EXPECT_EQ(drawn.wireNets.value(a), drawn.wireNets.value(b));
    EXPECT_EQ(d.circuit.nets.front().name, "OUT");
    const auto made = drawing::svgOf(board::displayOf(d, 0, "Wires"), "Page 1");
    QFile golden(QStringLiteral(BL_GOLDEN "/schematic-wires.svg"));
    if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
        ASSERT_TRUE(golden.open(QIODevice::WriteOnly));
        golden.write(made);
        return;
    }
    ASSERT_TRUE(golden.open(QIODevice::ReadOnly));
    EXPECT_TRUE(golden.readAll().replace("\r", "") == made);
}

TEST(BoardWires, FiftyOnAFullPage) {
    bench::needFonts();
    board::BoardDocument document("Wires", bench::wiredPage());
    bench::SchematicFixture canvas(document);
    const auto nets = document.circuit().nets;
    canvas.takeFifty(document.circuit().pages.front());
    canvas.dragFifty();
    canvas.drop();
    EXPECT_EQ(document.circuit().nets, nets);
    EXPECT_EQ(nets.size(), 100);
    EXPECT_EQ(document.circuit().pages.front().symbols[98].pose.at.y, 59 * kGrid);
    EXPECT_EQ(document.circuit().pages.front().lines.size(), 150);
}

// Every part of a busy page is moved a little every way. Nothing is refused but what brings a pin to something else.
TEST(BoardWires, OnlyTakenPlacesAreRefused) {
    int refused = 0;
    for (int seed = 0; seed < 3; ++seed) {
        auto d = bench::wiredPage();
        std::mt19937 random(900 + seed);
        d.circuit.components.resize(20);
        auto& page = d.circuit.pages.front();
        page.symbols.resize(20);
        page.lines.clear();
        for (int i = 0; i < 20; ++i)
            page.symbols[i].pose.at = at(12 + 16 * (i % 5) + int(random() % 3), 12 + 12 * (i / 5) + int(random() % 3));
        const auto pins = d.symbols->pins(d.circuit.components.front().symbol, 1);
        std::vector<std::pair<int, int>> open;
        for (int i = 0; i < 20; ++i)
            for (int j = 0; j < 2; ++j)
                open.push_back({i, j});
        std::shuffle(open.begin(), open.end(), random);
        const auto place = [&](auto pin) { return page.symbols[pin.first].pose.apply(pins[pin.second].at); };
        size_t wires = 0;
        for (size_t k = 0; k + 1 < open.size(); k += 2) {
            if (open[k].first == open[k + 1].first)
                continue;
            auto space = board::wireSpace(d, page);
            avoidOthers(space, page, board::pinsIn(d), place(open[k]), place(open[k + 1]));
            const auto path = wirePath(place(open[k]), place(open[k + 1]), space);
            ASSERT_GE(path.size(), 2u);
            addWire(page, path);
            ++wires;
            auto now = d;
            board::settle(now);
            ASSERT_EQ(now.circuit.nets.size(), wires) << "a new wire touched another";
        }
        board::settle(d);
        const auto space = board::wireSpace(d, page);
        for (int i = 0; i < 20; ++i)
            for (int k = 0; k < 49; ++k) {
                const auto by = at(k % 7 - 3, k / 7 - 3);
                if (by == Point{})
                    continue;
                auto moved = d;
                Stretched how;
                if (board::moveWired(moved, page.id, {page.symbols[i].id}, {by}, how)) {
                    board::settle(moved);
                    ASSERT_EQ(moved.circuit.nets.size(), wires);
                    continue;
                }
                ++refused;
                bool taken = false;
                for (const auto& pin : pins) {
                    const auto to = page.symbols[i].pose.apply(pin.at) + by;
                    taken |= space.pins.contains(to) || std::ranges::any_of(page.lines, [&](const auto& l) { return onWire(l, to); }) ||
                             std::ranges::any_of(space.boxes, [&](const auto& b) {
                                 return to.x > b.low.x && to.x < b.high.x && to.y > b.low.y && to.y < b.high.y;
                             });
                }
                EXPECT_TRUE(taken) << how.problem.toStdString();
            }
    }
    EXPECT_GT(refused, 100);
}

TEST(BoardWires, WiresKeepTheirCorners) {
    auto d = pairs();
    auto& page = d.circuit.pages.front();
    const auto pins = d.symbols->pins(d.circuit.components.front().symbol, 1);
    const auto a = page.symbols[0].pose.apply(pins.back().at), b = page.symbols[1].pose.apply(pins.front().at);
    // Down and round, although the straight way is free.
    page.lines.removeFirst();
    addWire(page, {a, a + at(2, 0), a + at(2, -8), b + at(-2, -8), b + at(-2, 0), b});
    const auto lines = [&](const board::Design& design) {
        std::set<std::pair<Point, Point>> out;
        for (const auto& l : design.circuit.pages.front().lines)
            if (l.from.x < at(40, 0).x && l.from.y < at(0, 14).y)
                out.insert(std::minmax(l.from, l.to));
        return out;
    };
    const auto set = [](std::vector<Point> path) {
        std::set<std::pair<Point, Point>> out;
        for (size_t i = 1; i < path.size(); ++i)
            out.insert(std::minmax(path[i - 1], path[i]));
        return out;
    };
    const auto moved = [&](QSet<QUuid> ids, Pose by) {
        auto next = d;
        Stretched how;
        EXPECT_TRUE(board::moveWired(next, page.id, ids, by, how)) << how.problem.toStdString();
        return next;
    };
    const auto first = page.symbols[0].id, second = page.symbols[1].id;
    EXPECT_EQ(lines(moved({first}, {at(-1, 1)})),
              set({a + at(-1, 1), a + at(2, 1), a + at(2, -8), b + at(-2, -8), b + at(-2, 0), b}));
    // Both ends: the whole wire goes along, turned with them too.
    EXPECT_EQ(lines(moved({first, second}, {at(1, -1)})),
              set({a + at(1, -1), a + at(3, -1), a + at(3, -9), b + at(-1, -9), b + at(-1, -1), b + at(1, -1)}));
    const auto turned = moved({first, second}, about(at(16, 12), 2));
    EXPECT_EQ(turned.circuit.pages.front().lines.size(), page.lines.size());
}

TEST(BoardWires, OpenPinsMarksAndLooseEnds) {
    auto d = pairs();
    auto& page = d.circuit.pages.front();
    const auto pins = d.symbols->pins(d.circuit.components.front().symbol, 1);
    const auto pin = [&](int symbol, int n) { return page.symbols[symbol].pose.apply(pins[n].at); };
    page.openMarks.append({QUuid::createUuid(), pin(0, 0)});
    const auto wire = page.lines.first().id; // R1.2 to R2.1
    Stretched how;
    auto next = d;
    ASSERT_TRUE(board::moveWired(next, page.id, {page.symbols[0].id}, {at(0, 3)}, how));
    EXPECT_FALSE(how.joins);
    EXPECT_EQ(next.circuit.pages.front().openMarks.front().at, pin(0, 0) + at(0, 3));

    // The end of a wire in the air goes to an open pin, and to another net: what is dragged there is meant.
    page.openMarks.clear();
    addWire(page, {pin(0, 0), pin(0, 0) + at(0, 6)});
    const auto loose = page.lines.last().id;
    next = d;
    ASSERT_TRUE(board::moveWired(next, page.id, {loose}, {pin(1, 1) - (pin(0, 0) + at(0, 6))}, how, pin(0, 0) + at(0, 6)));
    EXPECT_TRUE(how.joins);
    board::settle(next);
    EXPECT_TRUE(std::ranges::any_of(next.circuit.nets, [](const auto& net) { return net.pins.size() == 2 && net.pins[0].number == "1" && net.pins[1].number == "2"; }));
    // A part on another one would be shorted by it, and nets are not joined by moving parts.
    EXPECT_FALSE(board::moveWired(next, page.id, {page.symbols[0].id}, {page.symbols[1].pose.at - page.symbols[0].pose.at}, how));
    EXPECT_FALSE(how.problem.isEmpty());
    // Splitting keeps to the grid.
    page.lines.front().to = page.lines.front().from + at(5, 0);
    ASSERT_TRUE(middleOfWire(page, wire));
    EXPECT_EQ(middleOfWire(page, wire)->x % kGrid, page.lines.front().from.x % kGrid);
    page.lines.front().to = page.lines.front().from + at(1, 0);
    EXPECT_FALSE(middleOfWire(page, wire));
}
