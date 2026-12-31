#include "bench/ProjectFixture.h"
#include "drawing/Annotations.h"
#include "electrical/Reports.h"
#include "electrical/WiringDocument.h"
#include "python/Host.h"

#include <QGuiApplication>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace bl::electrical {
namespace {
Project twoLooms() {
    Project p;
    WireType type;
    type.name = "Blue";
    type.size = *wireSize("22 AWG");
    type.mass = 10; // synthetic test data in g/m
    p.types.wires.append(type);
    for (const QString& name : QStringList{"J1", "J2"}) {
        Device d;
        d.tag = name;
        d.partNumber = "Pair";
        d.pins = {{.number = "1", .name = "Live", .signal = "V"},
                  {.number = "2", .name = "Return", .signal = "G"}};
        p.devices.append(d);
    }
    for (int i = 0; i < 2; ++i) {
        auto& w = p.wires.emplaceBack();
        w.number = i ? "B" : "A";
        w.type = type.name;
        w.from = p.devices[0].pins[i].id;
        w.to = p.devices[1].pins[i].id;
        w.note = "Tag, \"one\"";
        if (!i)
            w.core = "Red";
        p.harnesses.append(Harness{.name = i ? "Back" : "Front", .wires = {w.id}});
    }
    p.cables.append(Cable{.tag = "C1", .cores = {p.wires[0].id}});
    checkProject(p);
    return p;
}

TEST(ElectricalReports, EveryPresetOfTwoHarnesses) {
    const auto p = twoLooms();
    const Lengths lengths{{p.wires[0].id, 100}, {p.wires[1].id, 240}};
    const auto check = [&](const QString& name, const ReportRows& expected) {
        EXPECT_EQ(reportRows(p, reportSpec(p, name), lengths), expected) << name.toStdString();
    };
    check("wires",
          {{"Wire", "From", "From pin", "To", "To pin", "Type", "Colour", "Size", "Cable", "Core", "Harness",
            "Length", "Mass"},
           {"A", "J1", "1", "J2", "1", "Blue", "", "22 AWG", "C1", "Red", "Front", "100.00 mm", "1.00 g"},
           {"B", "J1", "2", "J2", "2", "Blue", "", "22 AWG", "", "", "Back", "240.00 mm", "2.40 g"}});
    check("parts", {{"Kind", "Part", "Count", "Length", "Mass"},
                    {"Device", "Pair", "2", "", ""},
                    {"Wire", "Blue", "1", "240.00 mm", "2.40 g"},
                    {"Cable", "C1", "1", "100.00 mm", ""}});
    check("wire lengths", {{"Type", "Count", "Length", "Mass"}, {"Blue", "2", "340.00 mm", "3.40 g"}});
    check("cables",
          {{"Cable", "Type", "Core", "Wire", "From", "From pin", "To", "To pin", "Harness", "Length", "Mass"},
           {"C1", "", "Red", "A", "J1", "1", "J2", "1", "Front", "100.00 mm", "1.00 g"}});
    check("connectors", {{"Device", "Part", "Pin", "Name", "Signal", "Wires"},
                         {"J1", "Pair", "1", "Live", "V", "A"},
                         {"J1", "Pair", "2", "Return", "G", "B"},
                         {"J2", "Pair", "1", "Live", "V", "A"},
                         {"J2", "Pair", "2", "Return", "G", "B"}});
    check("devices",
          {{"Device", "Part", "Location", "Pins"}, {"J1", "Pair", "", "2"}, {"J2", "Pair", "", "2"}});
    check("terminals", {{"Device", "Pin", "Name", "Signal", "Wires", "Count"},
                        {"J1", "1", "Live", "V", "A", "1"},
                        {"J1", "2", "Return", "G", "B", "1"},
                        {"J2", "1", "Live", "V", "A", "1"},
                        {"J2", "2", "Return", "G", "B", "1"}});
}

TEST(ElectricalReports, InchCsvFilterOrderAndUnknownCut) {
    auto p = twoLooms();
    p.units.system = UnitSystem::Inch;
    const Lengths cuts{{p.wires[0].id, 25.4}};
    const auto totals = reportRows(p, reportSpec(p, "wire lengths"), cuts);
    EXPECT_EQ(totals.back(), (QStringList{"Blue", "2", "", ""}));
    ReportSpec spec{"wires", {"Note", "Length", "Mass"}, {"-Wire"}, {}, {}, "Harness=Front"};
    EXPECT_EQ(reportCsv(reportRows(p, spec, cuts)),
              "Note,Length,Mass\r\n\"Tag, \"\"one\"\"\",1.00 in,0.00 lb\r\n");
    spec.columns = {"Wire", "Count"};
    spec.filter.clear();
    saveReport(p, "Descending", spec);
    auto again = projectFrom(toJson(p));
    EXPECT_EQ(reportSpec(again, "Descending"), spec);
    EXPECT_EQ(reportRows(again, spec, {}).at(1).front(), "B");
    spec.groups = {"Harness"};
    spec.sums = {"Count"};
    spec.columns = {"Harness", "Count"};
    spec.order = {"Harness"};
    EXPECT_EQ(reportRows(p, spec, {}), (ReportRows{{"Harness", "Count"}, {"Back", "1"}, {"Front", "1"}}));
    spec.sums.clear(); // a group's count is how many there are, asked for or not
    spec.groups = {"Type"};
    spec.columns = {"Type", "Count"};
    spec.order.clear();
    EXPECT_EQ(reportRows(p, spec, {}).back(), (QStringList{"Blue", "2"}));
    spec.order = {"Bad"};
    EXPECT_THROW(saveReport(p, "Bad", spec), std::runtime_error);
    EXPECT_FALSE(p.reports.contains("Bad"));
}

TEST(ElectricalReports, NamesSortAsPeopleCountAndFormulasStayText) {
    Project p;
    for (const QString& number : QStringList{"W10", "W9", "W2", "=1+1"}) {
        p.wires.append(Wire{.number = number});
    }
    ReportSpec spec{"wires", {"Wire"}, {"Wire"}};
    const auto rows = reportRows(p, spec, {});
    EXPECT_EQ(rows, (ReportRows{{"Wire"}, {"=1+1"}, {"W2"}, {"W9"}, {"W10"}}));
    EXPECT_EQ(reportCsv(rows), "Wire\r\n'=1+1\r\nW2\r\nW9\r\nW10\r\n");
    spec.filter = "wire = w9"; // however it is written
    EXPECT_EQ(reportRows(p, spec, {}).back(), QStringList{"W9"});
    spec.filter = "what=1";
    EXPECT_THROW(reportRows(p, spec, {}), std::runtime_error);
}

TEST(ElectricalReports, SplitAndRefreshOnEditAndUndo) {
    WiringDocument doc("Test", twoLooms());
    auto spec = reportSpec(doc.project(), "connectors");
    spec.pageRows = 2;
    drawing::DrawingModel model;
    auto refresh = [&] {
        model = reportSheets(reportRows(doc.project(), spec, {}), "Pins", doc.units(), spec.pageRows);
    };
    QObject::connect(&doc, &WiringDocument::modelChanged, &doc, refresh);
    refresh();
    ASSERT_EQ(model.sheets.size(), 2u);
    doc.transact("Another pin", [](Project& p) {
        p.devices[1].pins.append(DevicePin{.number = "3", .name = "Spare"});
        return true;
    });
    ASSERT_EQ(model.sheets.size(), 3u);
    for (const auto& sheet : model.sheets) {
        ASSERT_EQ(sheet.annotations.size(), 1u);
        EXPECT_EQ(drawing::tableRows(model, sheet, sheet.annotations[0]).front(), spec.columns);
    }
    const auto& last = model.sheets.back().annotations[0].cells;
    EXPECT_EQ(last.size(), 2u);
    EXPECT_EQ(last.back().at(3), "Spare");
    doc.undo();
    EXPECT_EQ(model.sheets.size(), 2u);
}

TEST(ElectricalReports, FiveThousandWires) {
    const auto p = bench::wiringProject();
    size_t lines = 0;
    const QMap<QString, size_t> counts{{"devices", 100}, {"connectors", 5100}, {"terminals", 5100},
                                       {"wires", 5000}, {"cables", 0}, {"wire lengths", 1}, {"parts", 101}};
    for (const auto& name : presets()) {
        const auto rows = reportRows(p, reportSpec(p, name), {});
        EXPECT_EQ(rows.size(), counts.value(name) + 1) << name.toStdString();
        lines += rows.size();
    }
    EXPECT_EQ(lines, 15409u);
}

TEST(ElectricalReports, CliUsesTheSameRowsAndBytes) {
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        new QGuiApplication(argc, argv);
    }
    QTemporaryDir dir;
    python::HeadlessHost host;
    auto p = twoLooms();
    saveReport(p, "Assembly list", {"wires", {"Wire", "Note"}});
    WiringDocument doc("Panel", p);
    QString error;
    const auto input = dir.filePath("Panel.blelec");
    ASSERT_TRUE(host.save(doc, input, &error)) << error.toStdString();
    for (const QString& name : QStringList{"wires", "Assembly list"}) {
        QFile out(dir.filePath("test.csv"));
        QProcess run;
        run.start(QCoreApplication::applicationDirPath() + "/blcli",
                  {"report", input, name, "--csv", out.fileName()});
        ASSERT_TRUE(run.waitForFinished(10000)) << run.errorString().toStdString();
        ASSERT_EQ(run.exitCode(), 0) << run.readAllStandardError().toStdString();
        ASSERT_TRUE(out.open(QIODevice::ReadOnly));
        EXPECT_EQ(out.readAll(), reportCsv(reportRows(p, reportSpec(p, name), {})));
    }
}
} // namespace
} // namespace bl::electrical
