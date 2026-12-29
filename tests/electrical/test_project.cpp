#include "bench/ProjectFixture.h"

#include <QSet>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <random>

namespace bl::electrical {
namespace {

Device block(const QString& tag) {
    Device device;
    device.tag = tag;
    for (int i = 1; i <= 3; ++i) device.pins.emplaceBack().number = QString::number(i);
    return device;
}

Project pairOfBoards() {
    Project project;
    Device one = block("A1"), two = block("A3");
    one.pins[0].signal = "Supply";
    one.pins[0].kind = PinKind::PowerOutput;
    two.pins[0].name = "Power";
    two.pins[0].kind = PinKind::PowerInput;
    one.pins[1].signal = "Return";
    two.pins[1].kind = PinKind::Ground;
    project.devices = {one, two};
    for (int i = 0; i < 3; ++i) {
        auto& wire = project.wires.emplaceBack();
        wire.from = one.pins[i].id;
        wire.to = two.pins[i].id;
        wire.number = QString::number(10 + 2 * i);
    }
    return project;
}

TEST(ElectricalProject, MergeSplitAndManualNames) {
    auto p = pairOfBoards();
    const auto a = p.wires[0].id, b = p.wires[1].id, c = p.wires[2].id;
    const auto start = p.wires[0].from;
    const auto first = signalsOf(p);
    ASSERT_EQ(first.groups.size(), 3);
    EXPECT_EQ(first.of(a)->name, "Supply");
    EXPECT_EQ(first.of(b)->name, "Return");
    EXPECT_EQ(first.of(c)->name, "14");
    auto original = nameSignal(p, b, "Common");
    original = nameSignal(original, a, "Main");
    const auto joined = moveEnd(original, b, WireEnd::From, start);
    const auto result = signalsOf(joined);
    ASSERT_EQ(result.of(a), result.of(b));
    EXPECT_EQ(result.of(a)->id, a);
    EXPECT_EQ(result.of(a)->name, "Common");
    EXPECT_EQ(result.of(p.wires[1].from)->name, "Return");
    const auto split = signalsOf(moveEnd(joined, b, WireEnd::From, p.wires[1].from));
    EXPECT_EQ(split.of(a)->name, "Main");
    EXPECT_EQ(split.of(b)->name, "Common");
    EXPECT_EQ(signalsOf(nameSignal(original, a, {})).of(a)->name, "Supply");
    EXPECT_EQ(signalsOf(moveEnd(p, a, WireEnd::From, {})).of(a)->name, "Power");
    EXPECT_EQ(original.wires[1].from, p.wires[1].from);
}

TEST(ElectricalProject, SpliceDeleteAndLocks) {
    auto p = pairOfBoards();
    const QUuid wire = p.wires[0].id;
    p.harnesses.emplaceBack().name = "Door";
    p.harnesses[0].wires = {wire};
    p.cables.emplaceBack().tag = "C1";
    p.cables[0].cores = {wire};
    p.wires[0].colour = kGreenYellow;
    const auto spliced = splitWire(p, wire);
    ASSERT_EQ(spliced.wires.size(), 4);
    EXPECT_EQ(spliced.wires[0].id, wire);
    EXPECT_EQ(spliced.wires.last().number, "15");
    EXPECT_EQ(spliced.wires.last().colour, kGreenYellow);
    EXPECT_EQ(spliced.wires.last().to, p.wires[0].to);
    EXPECT_EQ(spliced.wires.last().from, spliced.splices.front().id);
    EXPECT_EQ(spliced.cables.front().cores.size(), 1);
    EXPECT_EQ(spliced.harnesses.front().wires.size(), 2);
    const auto connections = signalsOf(spliced);
    EXPECT_EQ(connections.of(wire), connections.of(spliced.wires.last().id));
    EXPECT_EQ(connections.of(wire)->splices.size(), 1);
    auto lettered = p;
    lettered.wires[1].number = "W7";
    lettered.wires[2].number = "Bus";
    EXPECT_EQ(splitWire(lettered, lettered.wires[1].id).wires.last().number, "W8");
    EXPECT_EQ(splitWire(lettered, lettered.wires[2].id).wires.last().number, "Bus1");
    const auto lost = deleteDevice(spliced, p.devices[1].id);
    EXPECT_EQ(lost.opened.size(), 3);
    EXPECT_TRUE(lost.project.wires.last().to.isNull());
    EXPECT_EQ(signalsOf(lost.project).groups.size(), 3);
    p.wires[0].locked = true;
    EXPECT_THROW(moveEnd(p, wire, WireEnd::To, {}), std::runtime_error);
    EXPECT_THROW(splitWire(p, wire), std::runtime_error);
    EXPECT_THROW(deleteDevice(p, p.devices[1].id), std::runtime_error);
    EXPECT_FALSE(p.wires[0].to.isNull());
}

TEST(ElectricalProject, NumbersLeaveGaps) {
    const auto a = pairOfBoards();
    EXPECT_EQ(nextTag(a, "A"), "A4");
    EXPECT_EQ(nextNumber(a), "15");
    EXPECT_EQ(nextNumber(a, "1"), "15");
    EXPECT_THROW(renameDevice(a, a.devices[1].id, "a1"), std::runtime_error);
    EXPECT_THROW(addDevice(a, block("A1")), std::runtime_error);
    Wire w;
    w.number = "10";
    EXPECT_THROW(addWire(a, w), std::runtime_error);
    auto b = renameDevice(a, a.devices[1].id, "Panel9");
    b = deleteDevice(b, a.devices[1].id).project;
    b = projectFrom(toJson(b));
    EXPECT_EQ(nextTag(b, "A"), "A4");
    EXPECT_EQ(nextTag(b, "panel"), "panel10");
    b = addDevice(b, block({}));
    EXPECT_EQ(b.devices.last().tag, "D1");
    b = addWire(b, {});
    EXPECT_EQ(b.wires.last().number, "15");
    EXPECT_EQ(b.wires[1].number, "12");
}

TEST(ElectricalProject, LibraryAndFileLinks) {
    auto p = pairOfBoards();
    p.assembly = {QUuid::createUuid(), "pump.blasm"};
    p.locations.emplaceBack().name = "Left";
    auto& device = p.devices[0];
    device.location = p.locations.front().id;
    device.board = {QUuid::createUuid(), "driver.blpcb"};
    device.pins[0].source = "J1.4";
    device.partNumber = "Board 45";
    device.component = {QUuid::createUuid(), QUuid::createUuid()};
    const auto& symbols = standardSymbols();
    ASSERT_FALSE(symbols.names().empty());
    device.symbol = symbols.names().front();
    p.symbols.append(*symbols.find(device.symbol));
    p.types = standardWires();
    ASSERT_FALSE(p.types.wires.isEmpty());
    ASSERT_FALSE(p.types.cables.isEmpty());
    p.wires[0].type = p.types.wires.front().name;
    p.wires[0].locked = true;
    p.wires[0].colour = kGreenYellow;
    p.wires[0].note = "Spare\nlead";
    auto& cable = p.cables.emplaceBack();
    cable.tag = "C1";
    cable.type = p.types.cables.front().name;
    for (qsizetype i = 0; i < p.types.cables.front().cores.size(); ++i) {
        auto& wire = p.wires.emplaceBack();
        wire.number = "C" + QString::number(i);
        cable.cores.append(wire.id);
    }
    p.types.cables[0].cores[0].wire.source = "Core data";
    auto& h = p.harnesses.emplaceBack();
    h.name = "Control";
    h.part = {QUuid::createUuid(), "wires.blpart"};
    h.wires = cable.cores;
    p = nameSignal(p, p.wires[1].id, "Common");
    p = splitWire(p, p.wires[1].id);
    const auto data = toJson(p).dump();
    const auto back = projectFrom(nlohmann::json::parse(data));
    EXPECT_EQ(toJson(back).dump(), data);
    EXPECT_EQ(back.types.wires, p.types.wires);
    EXPECT_EQ(back.types.cables, p.types.cables);
    EXPECT_EQ(back.devices[0].component, p.devices[0].component);
    EXPECT_EQ(back.devices[0].pins[0].source, "J1.4");
    EXPECT_EQ(signalsOf(back).of(p.wires[1].id)->name, "Common");
}

TEST(ElectricalProject, RefuseLostOrDoubledIds) {
    const auto original = toJson(pairOfBoards());
    for (int i = 0; i < 6; ++i) {
        auto data = original;
        auto& pin = data["devices"][0]["pins"][0];
        switch (i) {
        case 0: pin.erase("id"); break;
        case 1: data["wires"][0]["id"] = pin["id"]; break;
        case 2: data["wires"][1].erase("to"); break;
        case 3: data["devices"][0]["pins"].erase(0); break;
        case 4: data["schema"] = 100; break;
        case 5: data["devices"][0]["id"] = "not a uuid"; break;
        }
        try {
            projectFrom(data);
            FAIL() << "Accepted damaged project " << i;
        } catch (const std::runtime_error& e) {
            EXPECT_GT(std::string(e.what()).size(), 8u);
        }
    }
}

// Walk the graph from one item at a time, including bare pins and
// disconnected wire ends. This check shares no grouping code with Project.
void walk(const Project& p) {
    QHash<QUuid, QList<QUuid>> graph;
    for (const auto& d : p.devices) {
        for (const auto& pin : d.pins) graph.insert(pin.id, {});
    }
    for (const auto& s : p.splices) graph.insert(s.id, {});
    for (const auto& w : p.wires) {
        graph.insert(w.id, {});
        for (const auto& end : {w.from, w.to}) {
            if (!end.isNull()) {
                graph[w.id].append(end);
                graph[end].append(w.id);
            }
        }
    }
    const auto result = signalsOf(p);
    ASSERT_EQ(graph.size(), result.group.size());
    QSet<QUuid> seen;
    int count = 0;
    for (auto it = graph.cbegin(); it != graph.cend(); ++it) {
        if (seen.contains(it.key())) continue;
        ++count;
        const auto* group = result.of(it.key());
        ASSERT_NE(group, nullptr);
        QList<QUuid> queue{it.key()};
        QSet<QUuid> members;
        while (!queue.empty()) {
            const auto id = queue.takeLast();
            if (members.contains(id)) continue;
            members.insert(id);
            ASSERT_EQ(group, result.of(id));
            queue.append(graph.value(id));
        }
        seen.unite(members);
        ASSERT_EQ(members.size(), group->pins.size() + group->wires.size() + group->splices.size());
        QStringList choices;
        for (const auto& label : p.labels) {
            if (members.contains(label.anchor)) choices << label.name;
        }
        QStringList supplied, names, pins;
        for (const auto& d : p.devices) {
            for (const auto& pin : d.pins) {
                if (!members.contains(pin.id)) continue;
                if (!pin.signal.isEmpty()) supplied << pin.signal;
                if (!pin.name.isEmpty()) names << pin.name;
                pins << d.tag + "." + pin.number;
            }
        }
        choices << supplied << names;
        for (const auto& w : p.wires) {
            if (members.contains(w.id)) choices << w.number;
        }
        choices << pins;
        for (const auto& s : p.splices) {
            if (members.contains(s.id)) choices << s.tag;
        }
        ASSERT_FALSE(choices.empty());
        ASSERT_EQ(choices.front(), group->name);
    }
    EXPECT_EQ(count, result.groups.size());
}

TEST(ElectricalProject, TenThousandEdits) {
    std::mt19937 rng(441051);
    auto p = pairOfBoards();
    for (int i = 0; i < 10000; ++i) {
        SCOPED_TRACE(i);
        if (i % 100 == 0) p = pairOfBoards();
        const auto id = p.wires[rng() % p.wires.size()].id;
        const auto device = p.devices[rng() % p.devices.size()];
        const auto before = p;
        switch (rng() % 8) {
        case 0: p = renameDevice(p, device.id, "J" + QString::number(i)); break;
        case 1: p = splitWire(p, id); break;
        case 2: p = nameSignal(p, id, "Net" + QString::number(i)); break;
        case 3: p = nameSignal(p, id, {}); break;
        case 4:
            p = deleteDevice(p, device.id).project;
            p = addDevice(p, block("D" + QString::number(i)));
            break;
        case 5: p = moveEnd(p, id, WireEnd::From, p.splices.empty() ? QUuid{} : p.splices.last().id); break;
        default: p = moveEnd(p, id, WireEnd(rng() % 2), device.pins[rng() % 3].id); break;
        }
        ASSERT_NO_FATAL_FAILURE(walk(p));
        if (i % 31 == 0) {
            p = before;
            ASSERT_NO_FATAL_FAILURE(walk(p));
        }
    }
}

TEST(ElectricalProject, FiveThousandWires) {
    const auto p = bench::wiringProject();
    EXPECT_TRUE(bench::runsJoined(p, bench::joinRuns(p)));
    EXPECT_EQ(p.wires[49].to, p.devices[0].pins.back().id);
}

} // namespace
} // namespace bl::electrical
