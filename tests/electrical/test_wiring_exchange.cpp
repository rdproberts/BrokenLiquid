#include "bench/ProjectFixture.h"
#include "board/read/WiringFiles.h"
#include "electrical/WiringDocument.h"

#include <QDir>
#include <QFileInfo>
#include <gtest/gtest.h>

namespace bl::electrical::exchange {
namespace {
using namespace board::read;
QString fixture(const QString& ext) {
    return QFileInfo(QString::fromUtf8(__FILE__)).absoluteDir().filePath("data/control." + ext);
}
Project convert(const QByteArray& bytes) {
    return preview({}, wiringInput(bytes)).table.project;
}

TEST(ElectricalExchange, SameCircuitAndSelectablePartsAndNets) {
    QByteArray expected;
    for (QString type : {"net", "signals", "blocks"}) {
        auto file = openWiring(fixture(type));
        EXPECT_EQ(file.devices.size(), 3);
        EXPECT_EQ(file.nets.size(), 2);
        const auto all = preview({}, file);
        auto& p = all.table.project;
        EXPECT_EQ(p.wires.size(), 4);
        EXPECT_EQ(p.splices.size(), 1);
        EXPECT_EQ(signalsOf(p).groups.size(), 2);
        if (expected.isEmpty())
            expected = harnessText(p);
        EXPECT_EQ(harnessText(p), expected);
        EXPECT_FALSE(preview(p, file).different());
        auto pair = preview({}, file, {QStringList{"J1", "J2"}, QStringList{"Return"}});
        EXPECT_EQ(pair.table.project.devices.size(), 2);
        ASSERT_EQ(pair.table.project.wires.size(), 1);
        EXPECT_EQ(pair.table.project.splices.size(), 0);
        EXPECT_EQ(table::rowsOf(pair.table.project).front()[table::Signal], "Return");
        EXPECT_THROW(preview({}, file, {QStringList{"J7"}, {}}), std::runtime_error);
        auto again = convert(wiringBytes(p, file.format));
        EXPECT_EQ(signalsOf(again).groups.size(), 2);
        EXPECT_EQ(again.wires.size(), 4);
    }
}

TEST(ElectricalExchange, SinglePinNetKeepsItsName) {
    auto p = convert("*PART*\nJ1 Plug\n*NET*\n*SIGNAL* Isolated\nJ1.1\n*END*");
    ASSERT_TRUE(p.wires.empty());
    ASSERT_EQ(signalsOf(p).groups.size(), 1);
    EXPECT_EQ(signalsOf(p).groups.front().name, "Isolated");
}

TEST(ElectricalExchange, HarnessOneLinePerWireAndUndo) {
    auto p = preview({}, openWiring(fixture("yaml"))).table.project;
    ASSERT_EQ(p.wires.size(), 3);
    EXPECT_EQ(p.splices.size(), 1);
    EXPECT_EQ(p.cables.size(), 2);
    auto rows = table::rowsOf(p);
    EXPECT_EQ(rows[0][table::Colour], "RD");
    EXPECT_EQ(rows[1][table::CoreMark], "b");
    EXPECT_EQ(rows[0][table::From], "J 1");
    EXPECT_EQ(rows[1][table::ToPin], "1");
    EXPECT_EQ(rows[0][table::ToPin], "2");
    EXPECT_EQ(rows[0][table::Size], "0.5 mm²");
    p.devices.first().pins.first().kind = PinKind::Input;
    p.devices.first().pins.first().signal = "CAN H";
    p.wires[1].note = "Écran • 端子\nsecond line";
    auto first = harnessText(p);
    EXPECT_TRUE(first.contains("端子 1"));
    EXPECT_EQ(harnessText(convert(first)), first);
    EXPECT_EQ(harnessText(convert(harnessYaml(p))), first);
    EXPECT_FALSE(preview(p, wiringInput(first)).different());
    Wire next;
    next.number = "Свободный 1";
    next.from = p.splices.first().id;
    auto withWire = addWire(p, next);
    EXPECT_EQ(nextNumber(withWire, "Свободный"), "Свободный2");
    auto more = harnessText(withWire);
    EXPECT_TRUE(more.contains("Свободный 1"));
    auto lines = more.split('\n');
    ASSERT_EQ(lines.size(), first.split('\n').size() + 1);
    lines.removeIf([](auto& line) { return line.startsWith("wire "); });
    EXPECT_EQ(lines.join('\n'), first);
    EXPECT_EQ(harnessText(convert(harnessYaml(convert(more)))), more);
    WiringDocument d("test", p);
    auto pending = preview(d.project(), wiringInput(more));
    ASSERT_EQ(pending.table.added.size(), 1);
    EXPECT_EQ(d.project().wires.size(), 3);
    d.transact("Import", [&](Project& project) {
        project = pending.table.project;
        return true;
    });
    EXPECT_EQ(d.project().wires.size(), 4);
    d.undo();
    EXPECT_EQ(harnessText(d.project()), first);
}

TEST(ElectricalExchange, LabelsShieldsChainsAndTemplates) {
    auto p = convert(R"(connectors:
  A: {style: simple}
  B: {pincount: 1}
cables:
  C: {wirecount: 2, colors: [RD, GN], shield: true}
connections:
  - [A.J1, C: RD, B: 1, C: 2, A.J2]
  - [A.J3, C: s]
)");
    EXPECT_EQ(p.devices.size(), 4);
    ASSERT_EQ(p.wires.size(), 3);
    EXPECT_EQ(p.wires[0].to, p.wires[1].from);
    EXPECT_TRUE(p.wires[2].to.isNull());
    EXPECT_EQ(p.wires[2].core, "s");
}

TEST(ElectricalExchange, MatedConnectorsAndLooseEnds) {
    auto p = convert("connectors: {A: {pincount: 2}, B: {pins: [2, 1]}}\nconnections: [[A, <==>, B]]");
    ASSERT_EQ(p.wires.size(), 2);
    for (auto& row : table::rowsOf(p)) EXPECT_EQ(row[table::FromPin], row[table::ToPin]);
    const QByteArray defs = "connectors: {J: {style: simple}}\ncables: {C: {wirecount: 1}}\n";
    auto wired = convert(defs + "connections: [[J, C: 1]]");
    EXPECT_FALSE(wired.wires.front().from.isNull());
    auto removed = preview(wired, wiringInput(defs));
    EXPECT_TRUE(removed.table.project.wires.front().from.isNull());
}

// As people write it: templates that are named once, items with several entries, text blocks, lists over several lines.
TEST(ElectricalExchange, YamlAsPeopleWriteIt) {
    const auto p = convert(R"(%YAML 1.2
---
templates:
  - &plug
    type: Plug
    pinlabels: [GND, "VCC, 5 V",   # a comment, [with brackets
                RX, TX]
  - &lead {gauge: 0.25 mm2, colors: [BK, RD,
      YE, GN]}
metadata:
  title: >
    A lead
    in two lines
connectors:
  X1:
    <<: *plug
  X2:
    <<: *plug
    type: Socket
    notes:
cables:
  W1:
    <<: *lead
    wirecount: 4
    notes: |
      Twist it.

        Then: tape it # all along
additional_bom_items:
  - description: Label
    qty: 2
    designators:
      - X1
  - description: Tape
connections:
  -
    - X1: [1-4]
    - W1: [1-4]
    - X2: [1, 2, TX, RX]
)");
    ASSERT_EQ(p.devices.size(), 2);
    EXPECT_EQ(p.devices[0].partNumber, "Plug");
    EXPECT_EQ(p.devices[1].partNumber, "Socket") << "its own entry wins";
    ASSERT_EQ(p.devices[1].pins.size(), 4);
    EXPECT_EQ(p.devices[1].pins[1].name, "VCC, 5 V");
    ASSERT_EQ(p.wires.size(), 4);
    EXPECT_EQ(p.wires[2].note, "Twist it.\n\nThen: tape it # all along");
    const auto rows = table::rowsOf(p);
    EXPECT_EQ(rows[2][table::Colour], "YE");
    EXPECT_EQ(rows[2][table::ToPin], "4");
    EXPECT_EQ(rows[3][table::Size], "0.25 mm²");

    // One value that is used again and again inside others does not grow without end.
    QByteArray bomb = "a0: &a0 [x, x, x, x, x, x, x, x, x, x]\n";
    for (int i = 1; i < 12; ++i) {
        const auto last = "*a" + QByteArray::number(i - 1), name = "a" + QByteArray::number(i);
        bomb += name + ": &" + name + " [" + last + ", " + last + ", " + last + ", " + last + ", " + last + ", " + last + ", " + last + ", " + last + "]\n";
    }
    EXPECT_THROW(convert(bomb + "connectors: {A: {pincount: 1}}"), std::exception);
    EXPECT_THROW(convert("connectors: {A: *missing}"), std::exception);
}

TEST(ElectricalExchange, NetListsWithTitlesAndOlderEncodings) {
    const auto p = convert("*TITLE-V9*   of a program\n*PART*     ITEMS\nJ1 Jack\nC1 10\xB5" "F@C0805\n*MISC*\nany thing \"at all\n"
                           "*NET*      NETS\n*SIGNAL* Data  12 0\nJ1.1 C1.2\n*END*     OF FILE\nmore\n");
    ASSERT_EQ(p.devices.size(), 2);
    EXPECT_EQ(p.devices[0].partNumber, QString::fromUtf8("10µF@C0805"));
    EXPECT_EQ(p.wires.size(), 1);
    EXPECT_EQ(convert("[\nC1\n0805\n10\xB5" "F\n\n\n]\n(\nA\nC1-1\n)\n").devices[0].partNumber, QString::fromUtf8("10µF"));
    EXPECT_THROW(convert("harness 1\nconnector [\"J1\",\"10\xB5\"]"), std::exception);
}

TEST(ElectricalExchange, RejectDamageBeforeChangingAnything) {
    auto original = preview({}, openWiring(fixture("net"))).table.project;
    auto before = harnessText(original);
    const char* broken[] = {"",
                            "none",
                            "(export",
                            "(export)",
                            "(bad)",
                            "(export (components (comp (value x))))",
                            "(export (components (comp (ref U))) (nets (net (name G)(node (ref X)(pin 1)))))",
                            "*PART*\nX jack",
                            "*PART*\nX jack\n*NET*\n*SIGNAL* A\nX.1 X.1\n*END*",
                            "[\nJ1\n]",
                            "[\nJ1\nJack\n]\n(\nA\nJ1-1",
                            "harness 2",
                            "harness 1\nwire []",
                            "harness 1\nconnector [1]",
                            "harness 1\npin [\"missing\",\"1\"]",
                            "harness 1\nsplice [\"a\"]\nsplice [\"a\"]",
                            "connectors: [oops]",
                            "connectors:\n  J: {pincount: -2}",
                            "connectors:\n  A: {pins: [1,1]}",
                            "connectors: {J: {pincount: 1}}\nconnections: [[J: 3]]",
                            "cables:\n  C: {wirecount: 0}",
                            "connectors:\n  J: {pincount: 1}\n  J: {pincount: 2}",
                            "cables: {C: {wirecount: 1}}\nconnections: [[C: 2]]",
                            "connectors: {A: {style: simple}}\nconnections: [[A,B]]",
                            "cables:\n  X: {colors: [BU, RD}",
                            "connectors: &ref",
                            "connectors: {A: {pincount: 1}}\nnotes: [1, 2",
                            "connectors: {A: {pincount: 1}}\nnotes: 'open",
                            "cables: {C: {wirecount: 9999999}}"};
    for (auto input : broken) {
        EXPECT_THROW(preview(original, wiringInput(input)), std::exception) << input;
        EXPECT_EQ(harnessText(original), before);
    }
}

TEST(ElectricalExchange, LargeHarness) {
    auto bytes = harnessText(bench::wiringProject());
    auto change = preview({}, textInput(QString::fromUtf8(bytes)));
    EXPECT_EQ(change.table.added.size(), 5000);
    EXPECT_EQ(signalsOf(change.table.project).groups.size(), 100);
    EXPECT_EQ(harnessText(change.table.project), bytes);
}
} // namespace
} // namespace bl::electrical::exchange
