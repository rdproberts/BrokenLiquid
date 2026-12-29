#include "bench/DrillModel.h"
#include "bl/Version.h"
#include "fabrication/Production.h"
#include "fabrication/read/Drill.h"

#include <gtest/gtest.h>

#include <limits>
#include <set>
#include <stdexcept>

namespace bl::fabrication {
namespace {

TEST(FabricationProduction, ToolOrderAngledSlotThenRoundHole) {
    const std::vector<DrillHit> holes{
        {800'100, true, {-2'000'000, 0}, Point{1'000'000, 4'000'000}},
        {500'000, false, {2'000'000, 1'000'000}},
        {800'100, true, {12'345'000, -1}},
        {300'000, true, {0, 1'250'000}}};
    const auto result = writeDrills(holes, 4);
    const auto meta = std::string("; #@! TF.SameCoordinates\n; #@! TF.GenerationSoftware,BrokenLiquid,BrokenLiquid,") +
                      kVersion + "\nMETRIC\n";
    EXPECT_EQ(result.plated, "M48\n; #@! TF.FileFunction,Plated,1,4,PTH\n" + meta +
              "T01C0.300\nT02C0.8001\n%\nG05\nT01\nX0.000Y1.250\nT02\n"
              "G00X-2.000Y0.000\nM15\nG01X1.000Y4.000\nM16\nG05\nX12.345Y-0.000001\nM30\n");
    EXPECT_EQ(result.unplated, "M48\n; #@! TF.FileFunction,NonPlated,1,4,NPTH\n" + meta +
              "T01C0.500\n%\nG05\nT01\nX2.000Y1.000\nM30\n");
    EXPECT_EQ(result.plated, writeDrills(holes, 4).plated);
    const auto plot = read::drill(result.plated);
    EXPECT_TRUE(plot.unknown.empty());
    EXPECT_TRUE(plot.legacy.empty());
    ASSERT_EQ(plot.shapes.size(), 3u);
    EXPECT_EQ(plot.shapes.front().at, holes.back().start);
    EXPECT_EQ(plot.shapes[1].kind, read::Shape::Stroke);
    EXPECT_EQ(plot.shapes[1].edge.start, holes[0].start);
    EXPECT_EQ(plot.shapes[1].edge.end, *holes[0].end);
    EXPECT_EQ(plot.shapes[1].diameter, 800'100);
    EXPECT_EQ(plot.shapes[1].plated, true);
    EXPECT_EQ(plot.shapes[2].kind, read::Shape::Flash);
    EXPECT_EQ(plot.shapes[2].at, holes[2].start);
}

TEST(FabricationProduction, TenThousandHolesReadBack) {
    const auto grid = bench::drillGrid();
    const auto files = writeDrills(grid, 4);
    ASSERT_TRUE(bench::allHoles(files));
    for (bool plated : {false, true}) {
        const auto readBack = read::drill(plated ? files.plated : files.unplated);
        EXPECT_TRUE(readBack.unknown.empty());
        EXPECT_TRUE(readBack.legacy.empty());
        ASSERT_EQ(readBack.shapes.size(), 5000u);
        std::set<std::pair<Point, Length>> expected;
        for (const auto& hit : grid) {
            if (hit.plated == plated) expected.emplace(hit.start, hit.diameter);
        }
        for (const auto& shape : readBack.shapes) {
            ASSERT_EQ(shape.plated, plated);
            ASSERT_EQ(expected.erase({shape.at, shape.diameter}), 1u);
        }
        EXPECT_TRUE(expected.empty());
    }
}

TEST(FabricationProduction, ToolNumbersStopAt99) {
    std::vector<DrillHit> hits;
    for (int i = 0; i < 99; ++i) hits.push_back({400'000 + i, true, {i, 1}});
    const auto files = writeDrills(hits, 2);
    EXPECT_TRUE(files.unplated.empty());
    EXPECT_NE(files.plated.find("T99C0.400098\n"), std::string::npos);
    hits.push_back({700'000, true, {}});
    EXPECT_THROW(writeDrills(hits, 2), std::invalid_argument);
    hits = {{0, false, {}}};
    EXPECT_THROW(writeDrills(hits, 2), std::invalid_argument);
    hits = {{400'000, true, {}, Point{}}};
    EXPECT_THROW(writeDrills(hits, 2), std::invalid_argument);
}

TEST(FabricationProduction, PlacementsUseTheChosenOriginHeadingsAndOrder) {
    const std::vector<Placement> rows{{"J1", "端子, \"左\"", "Гнездо", {3'000'000, -1}, -30, false},
                                      {"R2", "10k", "0603", {4'500'000, 100'000}, 360, true}};
    auto table = referenceValuePackage();
    table.origin = {1'000'000, 100'000};
    EXPECT_EQ(writePlacements(rows, table),
              "Reference,Value,Package,X,Y,Angle,Side\r\n"
              "J1,\"端子, \"\"左\"\"\",Гнездо,2.000,-0.100001,330.000,Top\r\n"
              "R2,10k,0603,3.500,0.000,0.000,Bottom\r\n");
    table.columns = {{Field::Side, "Face"}, {Field::Reference, "Name, ref"}, {Field::X, "X in mm"}};
    table.bottomName = "B";
    EXPECT_EQ(writePlacements(rows, table),
              "Face,\"Name, ref\",X in mm\r\nTop,J1,2.000\r\nB,R2,3.500\r\n");
    table.columns.clear();
    EXPECT_THROW(writePlacements(rows, table), std::invalid_argument);
}

TEST(FabricationProduction, BottomAnglesFromAboveAndLookingAtTheFace) {
    // Centre to pin 1, looking down through the board, then after turning it like a book.
    // Board angle       0       90       45       180
    // Through board     ←       ↓        ↙         →
    // Component face    →       ↓        ↘         ←
    // Face angle        0      270      315       180
    std::vector<Placement> parts;
    for (int angle : {0, 90, 45, 180}) parts.push_back({"J" + std::to_string(angle), "", "", {}, double(angle), true});
    parts.push_back({"D", "", "", {}, 45, false});
    auto table = designatorMidLayer();
    EXPECT_EQ(writePlacements(parts, table),
              "Designator,Mid X,Mid Y,Layer,Rotation\r\n"
              "J0,0.000,0.000,Bottom,0.000\r\nJ90,0.000,0.000,Bottom,90.000\r\n"
              "J45,0.000,0.000,Bottom,45.000\r\nJ180,0.000,0.000,Bottom,180.000\r\n"
              "D,0.000,0.000,Top,45.000\r\n");
    table.bottom = BottomAngle::FaceOn;
    table.columns = {{Field::Angle, "Angle"}};
    EXPECT_EQ(writePlacements(parts, table), "Angle\r\n0.000\r\n270.000\r\n315.000\r\n180.000\r\n45.000\r\n");
    parts.front().angle = std::numeric_limits<double>::infinity();
    EXPECT_THROW(writePlacements(parts, table), std::invalid_argument);
}

std::string lines(std::initializer_list<std::string> rows) {
    std::string result;
    for (auto line : rows) {
        line.resize(80, ' ');
        result += line + "\r\n";
    }
    return result;
}

TEST(FabricationProduction, NetlistHasFixedColumnsAndDistinctAliases) {
    const std::vector<TestPoint> points{
        {"GND", "R1", "1", {1'500'000, -125'500}, {900'000, 600'000}, 0, Access::Bottom, -90},
        {"SENSOR_SUPPLY_RETURN", "", "", {}, {900'000, 0}, 300'000, Access::Both, 0, true},
        {"SENSOR_SUPPLY_REMOTE", "J2", "42", {1, 400'000}, {1'200'000, 0}, 800'000},
        {"NNAME00001", "J1", "A", {}, {600'000, 200'000}, 0, Access::Top},
        {"SENSOR_SUPPLY_RETURN", "J1", "B", {}, {600'000, 200'000}, 0, Access::Top},
        {"", "H1", "1", {}, {2'000'000, 0}, 2'000'000, Access::Both, 0, false, false}};
    EXPECT_EQ(writeTestNetlist(points, 4), lines({
        "P  VER   IPC-D-356A", "P  UNITS CUST 1", "P  IMAGE PRIMARY",
        "P  NNAME00001 NNAME00001", "P  NNAME00002 SENSOR_SUPPLY_REMOTE", "P  NNAME00003 SENSOR_SUPPLY_RETURN",
        "327GND              R1    -1          A04X+001500Y-000126X0900Y0600R270 S0",
        "317NNAME00003       VIA        MD0300PA00X+000000Y+000000X0900Y0000R000 S0",
        "317NNAME00002       J2    -42   D0800PA00X+000000Y+000400X1200Y0000R000 S0",
        "327NNAME00001       J1    -A          A01X+000000Y+000000X0600Y0200R000 S0",
        "327NNAME00003       J1    -B          A01X+000000Y+000000X0600Y0200R000 S0",
        "367N/C              H1    -1    D2000UA00X+000000Y+000000X2000Y0000R000 S0", "999"}));
}

TEST(FabricationProduction, AnyNetNameAndALargePad) {
    const std::vector<TestPoint> points{
        {"+5 V", "U1", "4", {}, {10'800'000, 9'999'000}, 0, Access::Top},
        {"Gehäuse", "J1", "1", {}, {600'000, 0}, 0, Access::Top},
        {"N/C", "J1", "2", {}, {600'000, 0}, 0, Access::Top},
        {std::string(70, 'a'), "J1", "3", {}, {600'000, 0}, 0, Access::Top}};
    EXPECT_EQ(writeTestNetlist(points, 2), lines({
        "P  VER   IPC-D-356A", "P  UNITS CUST 1", "P  IMAGE PRIMARY",
        "P  NNAME00001 +5_V", "P  NNAME00002 Geh_use", "P  NNAME00003 N/C", "P  NNAME00004 " + std::string(58, 'a'),
        "327NNAME00001       U1    -4          A01X+000000Y+000000X9999Y9999R000 S0",
        "327NNAME00002       J1    -1          A01X+000000Y+000000X0600Y0000R000 S0",
        "327NNAME00003       J1    -2          A01X+000000Y+000000X0600Y0000R000 S0",
        "327NNAME00004       J1    -3          A01X+000000Y+000000X0600Y0000R000 S0", "999"}));
}

TEST(FabricationProduction, NeverTruncateFieldsOrWrapNumbers) {
    std::vector<TestPoint> points{{"GND", "R1", "12345", {}, {400'000, 0}, 0, Access::Top}};
    EXPECT_THROW(writeTestNetlist(points, 2), std::invalid_argument);
    points[0].pin = "1";
    points[0].reference = "Left/R1";
    EXPECT_THROW(writeTestNetlist(points, 2), std::invalid_argument);
    points[0].reference = "R1";
    points[0].at.x = 1'000'000'000;
    EXPECT_THROW(writeTestNetlist(points, 2), std::invalid_argument);
    points[0].at.x = std::numeric_limits<Length>::min();
    EXPECT_THROW(writeTestNetlist(points, 2), std::invalid_argument);
}

} // namespace
} // namespace bl::fabrication
