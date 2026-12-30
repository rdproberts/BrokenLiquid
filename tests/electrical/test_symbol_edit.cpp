#include "electrical/SymbolEdit.h"

#include "board/Library.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace bl::electrical {
namespace {

TEST(ElectricalSymbolEdit, HundredPinsFiveWays) {
    QString tabs = "Name\tType\tPin\n", comma, spaced, duplicates;
    for (int i = 1; i <= 100; ++i) {
        tabs += QString("D%1\tinput\t%1\n").arg(i);
        comma += QString("%1,D%1,input\n").arg(i);
        spaced += QString("\n%1,D%1,input\r\n\n").arg(i);
        duplicates += QString("%1,D%2,input\n").arg(i == 100 ? 1 : i).arg(i);
    }
    QString ranges = "Number,Name,Kind\n1-50,D,in\n51-100,Q,out";
    for (const auto& text : {tabs, comma, ranges, duplicates, spaced}) {
        auto symbol = fromPins("Register", pinTable(text));
        ASSERT_EQ(symbol.units.size(), 1);
        auto& pins = symbol.units[0].pins;
        ASSERT_EQ(pins.size(), 100);
        EXPECT_EQ(pins[0].number, "1");
        EXPECT_EQ(pins[0].side, Side::Left);
        EXPECT_EQ(pins.last().side, text == ranges ? Side::Right : Side::Left);
        EXPECT_EQ(faultsOf(symbol).isEmpty(), text != duplicates) << faultsOf(symbol).join('\n').toStdString();
        if (text == duplicates) EXPECT_EQ(pins.last().number, "1");
    }
}

TEST(ElectricalSymbolEdit, ColumnsUnitsBusesAndExtraPin) {
    auto t = pinTable("Pin;Unit;Signal;Kind\n1;A;VCC;power\n2;A;D1;input\n3;A;EN;in\n4;A;D2;in\n"
                      "5;A;Q0;out\n6;A;GND;ground\n7;B;SEL;input");
    auto s = fromPins("U", t);
    ASSERT_EQ(s.units.size(), 2);
    const auto& pins = s.units.front().pins;
    EXPECT_EQ(pins.front().side, Side::Top);
    EXPECT_EQ(pins.last().side, Side::Bottom);
    EXPECT_EQ(pins[1].at.y - pins[3].at.y, kGrid);
    EXPECT_TRUE(faultsOf(s).empty()) << faultsOf(s).join('\n').toStdString();
    t.rows.append({"8", "A", "Q1", "out"});
    auto next = fromPins("U", t);
    for (int i = 0; i < pins.size(); ++i) EXPECT_EQ(next.units[0].pins[i], pins[i]);
    auto pair = fromPins("Pair", pinTable("1,GND\n2,VCC"));
    EXPECT_EQ(pair.units[0].pins[0].side, Side::Bottom);
    EXPECT_EQ(pair.units[0].pins[1].side, Side::Top);
    EXPECT_FALSE(pinTable("1,SIGNAL,in\n2,OUT,out").heading);
    auto columns = pinTable("A,1,CLK,in");
    columns.number = 1;
    columns.name = 2;
    columns.kind = 3;
    columns.unit = 0;
    EXPECT_EQ(fromPins("Clock", columns).units.front().name, "A");
    EXPECT_THROW(fromPins("Too many", pinTable("1-99999,D,in")), std::invalid_argument);
    EXPECT_THROW(fromPins("Missing", pinTable("number,name,kind\n1,Q,unknown")), std::invalid_argument);
}

TEST(ElectricalSymbolEdit, EditUndoSaveAndPlace) {
    SymbolEdit edit;
    edit.value = fromPins("Channel", pinTable("1-8,D,in\n9,Q,out"));
    const auto original = fileOf(edit.value);
    auto group = edit.group({Element::Pin, 1});
    ASSERT_EQ(group.size(), 8);
    edit.transform(group, Edit::Move, {kGrid, 0});
    EXPECT_FALSE(faultsOf(edit.value).empty());
    ASSERT_TRUE(edit.undo());
    EXPECT_EQ(fileOf(edit.value), original);
    ASSERT_TRUE(edit.redo());
    ASSERT_TRUE(edit.undo());
    edit.transform({{Element::Shape, 0}}, Edit::Copy, {kGrid, kGrid});
    EXPECT_EQ(edit.value.units[0].iec.size(), 2u);
    EXPECT_EQ(edit.value.units[0].ansi.size(), 1u);
    edit.transform({{Element::Shape, 1}}, Edit::Delete);
    edit.transform(group, Edit::Mirror);
    EXPECT_EQ(edit.value.units.front().pins.first().side, Side::Right);
    edit.transform(group, Edit::Turn);
    EXPECT_EQ(edit.value.units.front().pins.first().side, Side::Top);
    edit.transform(group, Edit::AlignX);
    EXPECT_EQ(edit.value.units.front().pins[0].at.x, edit.value.units.front().pins[1].at.x);
    ASSERT_TRUE(edit.undo() && edit.undo() && edit.undo());
    EXPECT_TRUE(faultsOf(edit.value).empty());
    QTemporaryDir folder;
    board::saveSymbol(folder.path(), edit.value);
    auto loaded = loadSymbol(board::symbolFile(folder.path(), "Channel"));
    EXPECT_EQ(original, fileOf(loaded));
    SymbolSet symbols;
    symbols.add(loaded);
    ASSERT_EQ(symbols.pins("Channel", 1).size(), 9u);
    EXPECT_FALSE(itemsOf(loaded, 1, SymbolStyle::Ansi, {{kGrid, kGrid}, 1, true}, {}).empty());
}

// What a table says of a pin goes before what its name looks like.
TEST(ElectricalSymbolEdit, SidesOfPins) {
    const auto side = [](const char* row) { return fromPins("X", pinTable(QString("number,name,kind\n1,%1").arg(row))).units[0].pins[0].side; };
    EXPECT_EQ(side("+IN,input"), Side::Left);
    EXPECT_EQ(side("+OUT,output"), Side::Right);
    EXPECT_EQ(side("+IN,"), Side::Left);
    EXPECT_EQ(side("+3V3,"), Side::Top);
    EXPECT_EQ(side("V+,"), Side::Top);
    EXPECT_EQ(side("AVDD,"), Side::Top);
    EXPECT_EQ(side("VOUT,power-output"), Side::Top);
    EXPECT_EQ(side("PGND,power"), Side::Bottom);
    EXPECT_EQ(side("VSS,passive"), Side::Bottom);
    EXPECT_EQ(side("GND_SENSE,input"), Side::Left);
}

TEST(ElectricalSymbolEdit, OutlinesOnGrid) {
    auto dxf = outlines("0\nSECTION\n2\nENTITIES\n0\nLINE\n10\n0\n20\n0\n11\n5\n21\n0\n0\nENDSEC\n0\nEOF\n", false);
    ASSERT_EQ(dxf.size(), 1u);
    EXPECT_NEAR(std::get<drawing::Curve2>(dxf[0].shape).length(), 5.08, 1e-9);
    auto svg = outlines(R"(<svg width="20mm" height="20mm" viewBox="0 0 20 20"><circle cx="10" cy="10" r="5"/></svg>)", true);
    ASSERT_EQ(svg.size(), 1u);
    EXPECT_NEAR(std::get<drawing::Curve2>(svg[0].shape).radius, 5.08, 1e-9);
}

TEST(ElectricalSymbolEdit, ADrawingBecomesASupplySymbol) {
    const auto line = [](drawing::P2 a, drawing::P2 b) { return SymbolShape{drawing::Curve2::line(a, b)}; };
    // Only a bar: it gets the pin that ends on its wire, and shows its name.
    Symbol bar{.name = "rail", .title = "Rail", .units = {SymbolUnit{.iec = {line({-2, 2.54}, {2, 2.54})}}}};
    EXPECT_FALSE(asSupply(bar, false).supply);
    const Symbol above = asSupply(bar, true);
    EXPECT_EQ(faultsOf(above).join("; ").toStdString(), "");
    ASSERT_EQ(above.units[0].pins.size(), 1);
    EXPECT_EQ(above.units[0].pins[0].at, Point{});
    EXPECT_EQ(above.units[0].pins[0].side, Side::Bottom);
    EXPECT_EQ(above.units[0].pins[0].length, 2'540'000);
    // Below the wire it hangs, as a ground does.
    bar.units[0].iec = {line({-2, -2.54}, {2, -2.54}), line({-1, -3.2}, {1, -3.2})};
    const Symbol below = asSupply(bar, true);
    EXPECT_EQ(faultsOf(below).join("; ").toStdString(), "");
    EXPECT_EQ(below.units[0].pins[0].side, Side::Top);
    EXPECT_LT(below.units[0].fields[0].at.y, -3.2);
    // A pin that was drawn elsewhere takes the drawing along to the origin.
    Symbol away = above;
    away.supply = false;
    away.units[0].pins[0].at = {2 * kGrid, 3 * kGrid};
    away.units[0].iec = {line({3.08, 10.16}, {7.08, 10.16})};
    away.units[0].fields[0].at = {5.08, 10.66};
    EXPECT_FALSE(faultsOf([&] { Symbol s = away; s.supply = true; return s; }()).isEmpty());
    const Symbol back = asSupply(away, true);
    EXPECT_EQ(faultsOf(back).join("; ").toStdString(), "");
    EXPECT_NEAR(std::get<drawing::Curve2>(back.units[0].iec[0].shape).a.x, -2.0, 1e-9);
    EXPECT_NEAR(back.units[0].fields[0].at.y, 3.04, 1e-9);
    // Two pins are too many, and nothing is thrown away for that: the check says so.
    Symbol two = above;
    two.units[0].pins.append(Pin{.number = "2", .at = {0, 2 * kGrid}});
    EXPECT_EQ(asSupply(two, true).units[0].pins.size(), 2);
    EXPECT_TRUE(faultsOf(two).contains("A supply symbol has one unit with one pin"));
    EXPECT_FALSE(symbolFrom(nlohmann::json::parse(fileOf(asSupply(above, false)).toStdString())).supply);
    EXPECT_TRUE(symbolFrom(nlohmann::json::parse(fileOf(above).toStdString())).supply);
}

} // namespace
} // namespace bl::electrical
