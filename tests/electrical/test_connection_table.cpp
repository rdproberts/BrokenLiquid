#include "bench/ProjectFixture.h"
#include "electrical/ConnectionTable.h"
#include "electrical/WiringDocument.h"

#include <QDir>
#include <QFile>
#include <QStringConverter>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace bl::electrical::table {
namespace {

QByteArray example(int n) {
    auto name = QStringLiteral("data/wiring-%1.csv").arg(n, 2, 10, QLatin1Char('0'));
    QFile f(QFileInfo(__FILE__).absoluteDir().filePath(name));
    EXPECT_TRUE(f.open(QIODevice::ReadOnly));
    return f.readAll();
}

Preview imported(const QByteArray& csv, const Project& p = {}) {
    auto change = preview(p, read(csv).mapped());
    change.requireValid();
    return change;
}

TEST(ElectricalTable, TenSheetsTwiceAndBack) {
    const int counts[]{2, 1, 1, 1, 2, 2, 1, 3, 1, 1};
    for (int n = 1; n <= 10; ++n) {
        SCOPED_TRACE(n);
        auto bytes = example(n);
        auto first = imported(bytes);
        ASSERT_EQ(first.added.size(), counts[n - 1]);
        auto second = imported(bytes, first.project);
        EXPECT_FALSE(second.different());
        EXPECT_EQ(second.same, first.added);
        EXPECT_EQ(toJson(second.project), toJson(first.project));
        auto saved = projectFrom(toJson(first.project));
        auto csv = csvOf(saved);
        EXPECT_EQ(csvOf(imported(csv).project), csv);
        EXPECT_EQ(csvOf(first.project), csv);
    }
    EXPECT_EQ(imported(example(2)).project.wires.front().note, QString::fromUtf8("Réserve"));
    EXPECT_EQ(imported(example(4)).project.wires.front().note, "Lamp, red \"A\"\nleft side");
    EXPECT_EQ(imported(example(6)).project.wires.front().size->unit, WireSize::Unit::Awg);
    EXPECT_EQ(imported(example(10)).project.wires.front().note, "  core A  ");
}

TEST(ElectricalTable, EncodingDelimiterAndRemappedColumns) {
    QStringEncoder utf16(QStringConverter::Utf16, QStringConverter::Flag::WriteBom);
    QByteArray input = utf16.encode(QString::fromUtf8("sep=|\nfirst|second|area|notes\nP1.1|P2.2|0,5|Grün\n"));
    auto sheet = read(input);
    EXPECT_EQ(sheet.separator, '|');
    sheet.mapping = {From, To, Size, Note};
    auto first = preview({}, sheet.mapped());
    first.requireValid();
    ASSERT_EQ(first.project.wires.size(), 1);
    EXPECT_EQ(first.project.wires.front().size->value, 0.5);
    EXPECT_EQ(first.project.wires.front().note, QString::fromUtf8("Grün"));
    sheet.mapping[0] = To;
    EXPECT_THROW(sheet.mapped(), std::runtime_error);
    EXPECT_THROW(read("a,\"b"), std::runtime_error);
    auto simple = imported("X.1\tY.A\nX.2\tY.B\n");
    EXPECT_EQ(simple.added.size(), 2);
}

TEST(ElectricalTable, HeadingsUnderATitleAndGaugeNumbers) {
    auto sheet = read("Motor cabinet wiring;;;\nIssue 3;;;\nWire;From;To;Wire gauge\nW1;J1.1;M1.U;22\nW2;J1.2;M1.V;0,75\n");
    EXPECT_EQ(sheet.above, 2);
    auto p = preview({}, sheet.mapped());
    p.requireValid();
    ASSERT_EQ(p.project.wires.size(), 2);
    EXPECT_EQ(p.project.wires[0].size->unit, WireSize::Unit::Awg);
    EXPECT_EQ(p.project.wires[0].size->value, 22);
    EXPECT_EQ(p.project.wires[1].size->unit, WireSize::Unit::Mm2);
    for (const char* heading : {"Section (mm\xC2\xB2)", "Cross-section mm2", "Size (AWG)", "AWG"})
        EXPECT_EQ(read(QByteArray("Wire,") + heading + "\nW1,22").mapping.last(), Size) << heading;
    EXPECT_EQ(imported("Wire,From,To,Size\nW1,J1.1,J2.1,16").project.wires[0].size->unit, WireSize::Unit::Mm2);
}

TEST(ElectricalTable, DeletingWires) {
    auto p = imported("Wire,From,To,Cable,Harness,Signal\nW1,J1.1,J2.1,C1,H,A\nW2,J1.2,J2.2,C1,H,B\n").project;
    p = deleteWires(p, {p.wires[1].id});
    ASSERT_EQ(p.wires.size(), 1);
    EXPECT_EQ(p.cables[0].cores.size(), 1);
    EXPECT_EQ(p.harnesses[0].wires.size(), 1);
    EXPECT_EQ(p.labels.size(), 1);
    EXPECT_EQ(p.devices.size(), 2);
    EXPECT_EQ(nextNumber(p, "W"), "W3");
    p.wires[0].locked = true;
    EXPECT_THROW(deleteWires(p, {p.wires[0].id}), std::runtime_error);
}

TEST(ElectricalTable, PreviewDifferenceSharedTerminalAndUndo) {
    auto first = imported(example(1));
    WiringDocument doc("Panel", first.project);
    ASSERT_EQ(doc.project().wires[0].from, doc.project().wires[1].from);
    EXPECT_EQ(doc.connections().groups.size(), 1);
    auto next = imported("Wire,From,To,Color\nW1,J1.3,M1.U,RD\nW2,J1.3,M1.V,green\nW3,J1.3,J5.A,BU", doc.project());
    EXPECT_EQ(next.added, QStringList{"W3"});
    EXPECT_EQ(next.devices, QStringList{"J5"});
    EXPECT_EQ(next.pins, QStringList{"M1.V"});
    EXPECT_EQ(imported("Wire,From,To\nW4,J1.33,M1.U", doc.project()).pins, QStringList{"J1.33"});
    EXPECT_EQ(next.changed, QStringList{"W2"});
    EXPECT_EQ(next.same, QStringList{"W1"});
    EXPECT_EQ(next.project.wires[1].id, doc.project().wires[1].id);
    EXPECT_EQ(next.project.wires[1].size, doc.project().wires[1].size);
    EXPECT_EQ(doc.project().wires.size(), 2);
    EXPECT_TRUE(doc.transact("Paste", [&](Project& p) { p = next.project; return true; }));
    EXPECT_EQ(doc.project().wires.size(), 3);
    doc.undo();
    EXPECT_EQ(toJson(doc.project()), toJson(first.project));
    doc.redo();
    EXPECT_EQ(doc.project().wires.size(), 3);
}

TEST(ElectricalTable, NamesOpenEndsLocksAndMistakesByCell) {
    auto p = imported(example(1)).project;
    p.devices[0].pins[0].name = "Port";
    auto existing = imported("Wire,From,To\nW1,J1.Port,M1.U", p);
    EXPECT_FALSE(existing.different());
    auto mistake = preview(p, read("Wire,Colour,Size\nW1,indigo,0\nW1,BU,0.5").mapped());
    ASSERT_GE(mistake.issues.size(), 3);
    EXPECT_EQ(mistake.issues[0].field, Colour);
    EXPECT_EQ(mistake.issues[1].field, Size);
    EXPECT_THROW(mistake.requireValid(), std::runtime_error);
    p.wires[0].locked = true;
    EXPECT_THROW(imported("Number,From\nW1,Q.1", p), std::runtime_error);
    p.wires[0].locked = false;
    auto open = imported("Number,From,Colour\nW1,,", p);
    EXPECT_TRUE(open.project.wires[0].from.isNull());
    EXPECT_FALSE(open.project.wires[0].colour);
    EXPECT_EQ(open.project.wires[0].to, p.wires[0].to);
    EXPECT_THROW(imported("Wire,Cable,Core\nW1,C1,A\nW2,C1,A", p), std::runtime_error);
    Row rename;
    rename.id = p.wires[0].id;
    rename.cells[Number] = "W10";
    auto done = preview(p, {rename});
    done.requireValid();
    EXPECT_EQ(done.project.wires[0].number, "W10");
    EXPECT_EQ(done.project.wires[0].id, rename.id);
}

TEST(ElectricalTable, FiveThousand) {
    auto csv = csvOf(bench::wiringProject());
    auto first = imported(csv);
    ASSERT_EQ(first.added.size(), 5000);
    EXPECT_EQ(signalsOf(first.project).groups.size(), 100);
    auto again = imported(csv, first.project);
    EXPECT_EQ(again.same.size(), 5000);
    EXPECT_FALSE(again.different());
    Row edit;
    edit.id = first.project.wires[4999].id;
    edit.cells[Colour] = "GY";
    auto updated = preview(first.project, {edit});
    updated.requireValid();
    EXPECT_EQ(updated.changed.size(), 1);
    EXPECT_EQ(updated.project.wires[4999].colour, wireColour("GY"));
}

} // namespace
} // namespace bl::electrical::table
