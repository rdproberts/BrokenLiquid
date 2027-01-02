#include "bench/LayerSample.h"
#include "fabrication/Gerber.h"
#include "fabrication/read/Drill.h"
#include "fabrication/read/Gerber.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace bl::fabrication {
namespace gerber_out = gerber; // here `gerber` is the reader
}

namespace bl::fabrication::read {
namespace {

const std::string metric = "%MOMM*%%FSLAX36Y36*%";
const std::string flash = "D13*X0Y0D03*M02*";

TEST(FabricationRead, OnePictureThreeWays) {
    const auto pad = gerber(metric + "%ADD13R,4X2*%" + flash);
    const auto region = gerber(metric +
        "G01*G36*X-2000000Y-1000000D02*X2000000D01*Y1000000D01*X-2000000D01*Y-1000000D01*G37*M02*");
    const auto parameter = gerber(metric + "%AMPad*$3=($1+2)x2/2*21,1,$3,$2,0,0,0*%%ADD13Pad,2X2*%" + flash);
    EXPECT_EQ(pad.polygons().area(), 8e12);
    EXPECT_EQ(pad.polygons(), region.polygons());
    EXPECT_EQ(pad.polygons(), parameter.polygons());
}

TEST(FabricationRead, AperturesHolesAndClear) {
    for (const std::string type : {"C,3", "R,4X2", "O,3X2", "P,4X6X45"}) {
        const auto image = gerber(metric + "%ADD13" + type + "X1*%" + flash).polygons();
        EXPECT_FALSE(image.contains({}));
        EXPECT_TRUE(image.contains({800'000, 0}));
    }
    const auto masked = gerber(metric + "%ADD13R,4X4X2X2*%" + flash);
    EXPECT_FALSE(masked.legacy.empty());
    EXPECT_EQ(masked.polygons().area(), 12e12);
    const auto clear = gerber(metric +
        "%ADD20R,4X4*%%ADD21R,2X2*%D20*X0Y0D03*%LPC*%D21*D03*%LPD*%X1000000D03*M02*");
    EXPECT_EQ(clear.polygons().area(), 14e12);
}

// Dark and clear shapes by chance, over each other and beside each other: the picture is the one that comes of taking them one by one.
TEST(FabricationRead, ClearCutsOnlyWhatIsThereBefore) {
    std::mt19937 random(188);
    const auto any = [&](int low, int high) { return std::uniform_int_distribution(low, high)(random); };
    for (int round = 0; round < 200; ++round) {
        Plot plot;
        Area expected;
        const int count = any(1, 40), room = any(2, 30);
        for (int i = 0; i < count; ++i) {
            const Point low{any(0, room) * 500'000, any(0, room) * 500'000};
            const Area area = any(0, 3) ? Area::rectangle(low, low + Point{any(1, 8) * 500'000, any(1, 8) * 500'000}) : Area::circle(low, any(1, 6) * 300'000);
            const bool clear = any(0, 1) == 1;
            plot.shapes.push_back({.clear = clear, .mask = std::make_shared<const Area>(area)});
            expected = clear ? expected.subtract(area) : Area::join(std::vector{expected, area});
        }
        const Area made = plot.polygons();
        EXPECT_TRUE(made.subtract(expected).offset(-5).empty() && expected.subtract(made).offset(-5).empty()) << round;
    }
}

TEST(FabricationRead, AttributesAndLegacyComments) {
    const auto p = gerber(metric +
        "%TF.FileFunction,Copper,L2,Bot*%%TA.AperFunction,ViaPad*%%ADD10C,1*%%TD.AperFunction*%"
        "G04 #@! TO.N,Bus\\u002C\\u0025\\u002A\\u005C\\U000003BC*D10*X1Y2D03*"
        "%TD.N*%%TO.P,J2,1,入力*%X3D03*%TD*%Y4D03*%ZZfuture*%M02*");
    EXPECT_EQ(p.file.at(".FileFunction").back(), "Bot");
    ASSERT_EQ(p.shapes.size(), 3u);
    EXPECT_EQ(p.shapes[0].attributes.at(".N").at(0), "Bus,%*\\μ");
    EXPECT_EQ(p.shapes[1].attributes.at(".P").back(), "入力");
    EXPECT_FALSE(p.shapes[1].attributes.contains(".N"));
    EXPECT_FALSE(p.shapes[2].attributes.contains(".P"));
    EXPECT_EQ(p.shapes[2].attributes.at(".AperFunction").at(0), "ViaPad");
    EXPECT_EQ(p.unknown, std::vector<std::string>{"ZZfuture"});
}

TEST(FabricationRead, LegacySquareEnds) {
    const auto p = gerber(metric + "%ADD13R,1X2*%D13*X0Y0D02*G01X4000000Y0D01*M02*");
    EXPECT_FALSE(p.legacy.empty());
    EXPECT_EQ(p.polygons(), Area::rectangle({-500'000, -1'000'000}, {4'500'000, 1'000'000}));
}

TEST(FabricationRead, MacroShapes) {
    const auto stamp = [](const std::string& lines) {
        return gerber(metric + "%AMSample*" + lines + "%%ADD13Sample*%" + flash);
    };
    auto ink = stamp("0 test*21,1,3,3,0,0,0*1,0,1,0,0*").polygons();
    EXPECT_FALSE(ink.contains({0, 0}));
    EXPECT_TRUE(ink.contains({800'000, 0}));
    EXPECT_EQ(stamp("20,1,2,-2,0,2,0,90*").polygons().area(), 8e12);
    EXPECT_EQ(stamp("2,1,2,-2,0,2,0,0*").polygons().area(), 8e12);
    EXPECT_EQ(stamp("22,1,3,4,0,0,0*").polygons().area(), 12e12);
    EXPECT_EQ(stamp("4,1,3,0,0,2,0,1,2,0,0,0*").polygons().area(), 2e12);
    EXPECT_EQ(stamp("5,1,4,0,0,2,0*").polygons().area(), 2e12);
    EXPECT_FALSE(stamp("6,0,0,3,0.2,0.3,2,0.1,3,0*").polygons().empty());
    ink = stamp("7,0,0,4,1,0.2,0*").polygons();
    EXPECT_FALSE(ink.contains({1'000'000, 0}));
    EXPECT_TRUE(ink.contains({1'000'000, 1'000'000}));
    EXPECT_FALSE(stamp("80,1*").unknown.empty());
}

TEST(FabricationRead, MirrorTurnScaleAndRepeat) {
    const auto p = gerber(metric +
        "%AMOff*1,1,0.5,1,0*%%ADD10Off*%%LMX*%%LR90*%%LS2*%D10*"
        "%SRX2Y2I4J5*%X0Y0D03*%SR*%M02*");
    ASSERT_EQ(p.shapes.size(), 4u);
    EXPECT_EQ(p.shapes[1].at, (Point{0, 5'000'000}));
    EXPECT_EQ(p.shapes[2].at, (Point{4'000'000, 0}));
    EXPECT_TRUE(p.polygons().contains({0, -2'000'000}));
    EXPECT_FALSE(p.polygons().contains({0, 2'000'000}));
    EXPECT_EQ(p.shapes.front().mask, p.shapes.back().mask);
}

TEST(FabricationRead, NestedBlocksInvertPolarity) {
    const auto p = gerber(metric +
        "%ADD10R,2X2*%%ADD11R,1X1*%%ABD20*%D10*X0Y0D03*%LPC*%D11*D03*%LPD*%%AB*%"
        "%ABD21*%D20*X2000000Y0D03*%AB*%D21*X1000000Y0D03*%LPC*%X5000000D03*M02*");
    ASSERT_EQ(p.shapes.size(), 4u);
    for (const auto& item : p.shapes) EXPECT_TRUE(item.fromBlock);
    EXPECT_FALSE(p.shapes[0].clear);
    EXPECT_TRUE(p.shapes[1].clear);
    EXPECT_TRUE(p.shapes[2].clear);
    EXPECT_FALSE(p.shapes[3].clear);
    EXPECT_EQ(p.shapes[0].at.x, 3'000'000);
    EXPECT_EQ(p.polygons().area(), 4e12);
}

TEST(FabricationRead, QuadrantsRegionAndFullCircle) {
    const auto p = gerber(metric +
        "%ADD10C,0.1*%D10*G74*X1000000Y0D02*G03X0Y1000000I1000000J0D01*"
        "G75*G02X0Y1000000I0J-1000000D01*G36*X0Y1000000D02*I0J-1000000D01*G37*M02*");
    ASSERT_EQ(p.shapes.size(), 3u);
    EXPECT_EQ(p.shapes[0].edge.centre, Point{});
    EXPECT_EQ(p.shapes[1].edge.start, p.shapes[1].edge.end);
    EXPECT_TRUE(p.shapes[1].edge.clockwise);
    EXPECT_FALSE(p.shapes[1].polygons().contains({}));
    EXPECT_TRUE(p.shapes[2].polygons().contains({}));
}

TEST(FabricationRead, OldCommandsAndUnits) {
    auto p = gerber("%FSTAX24Y24*%G70*%ADD12C,0.01*%G54D12*G90*X01Y01D02*G91*G01X01D01*Y01*M00*");
    ASSERT_EQ(p.shapes.size(), 2u);
    EXPECT_EQ(p.shapes[0].edge.end, (Point{50'800'000, 25'400'000}));
    EXPECT_EQ(p.shapes[1].edge.end.y, 50'800'000);
    EXPECT_EQ(p.shapes[1].diameter, 254'000);
    EXPECT_FALSE(p.legacy.empty());
    p = gerber("%FSLAX24Y24*%G71*%INData*%%LNTrace*%%IPNEG*%%MIA1B0*%%OFA1B0*%"
               "%IR90*%%SFA2B2*%%ADD10C,1*%D10*X10000Y0D03*M02*");
    EXPECT_EQ(p.file.at(".FilePolarity").front(), "Negative");
    // Mirrored to -1, scaled to -2, moved to -1 and then turned.
    EXPECT_EQ(p.shapes.at(0).at, (Point{0, -1'000'000}));
    EXPECT_EQ(p.shapes[0].diameter, 2'000'000);
    p = gerber("%FSLAX24Y24*%%MOMM*%%ASAYBX*%%IR90*%%OFA1B0*%%ADD10R,2X1*%D10*X10000Y30000D03*M02*");
    EXPECT_EQ(p.shapes.at(0).at, (Point{2'000'000, -3'000'000})); // (2, 3) turned to (-3, 2), then exchanged
    EXPECT_EQ(p.polygons().bounds().high, (Point{3'000'000, -2'500'000}));
}

TEST(FabricationRead, BlockLeavesItsSettings) {
    const auto p = gerber(metric + "%ADD10C,1*%%ADD11C,2*%D10*%ABD20*%D11*%LPC*%X0Y0D03*%AB*%X1000000Y0D03*M02*");
    ASSERT_EQ(p.shapes.size(), 1u);
    EXPECT_EQ(p.shapes[0].tool, 11);
    EXPECT_TRUE(p.shapes[0].clear);
}

TEST(FabricationRead, ArcsAsProgramsRoundThem) {
    // A quarter whose rounded end is a hair past 90 degrees, and a quarter arc of no length.
    auto p = gerber("%FSLAX24Y24*%%MOMM*%%ADD10C,0.1*%D10*G74*X10000Y0D02*G03X-1Y10000I10000J0D01*"
                    "X-1Y10000I0J10000D01*M02*");
    ASSERT_EQ(p.shapes.size(), 2u);
    EXPECT_EQ(p.shapes[0].edge.centre, Point{});
    EXPECT_FALSE(p.shapes[1].edge.centre);
    // The centre is 300 nm off: the curve still ends where it should.
    p = gerber(metric + "G75*G36*X1000000Y0D02*G03X-1000000Y0I-1000300J0D01*G01X1000000D01*G37*M02*");
    EXPECT_NEAR(p.polygons().area(), std::numbers::pi / 2 * 1e12, 1e9);
    EXPECT_THROW(gerber(metric + "G75*X1000000Y0D02*G03X0Y500000I-1000000J0D01*M02*"), std::runtime_error);
}

TEST(FabricationRead, RegionsAsOlderFilesWriteThem) {
    // The start before G36, a move too many, and the last side left out.
    const auto p = gerber(metric + "G01*X0Y0D02*G36*X2000000D01*Y1000000D01*X0D01*X5000000D02*G37*M02*");
    ASSERT_EQ(p.shapes.size(), 1u);
    EXPECT_EQ(p.polygons().area(), 2e12);
    EXPECT_EQ(p.legacy, (std::vector<std::string>{"region without a start", "open region"}));
}

TEST(FabricationRead, EachOldCommandIsNamedOnce) {
    const auto p = gerber(metric + "%ADD10C,1*%N1G04 X1Y1*N2D10*N3X0Y0D03*N4X1000000*N5X2000000*M02*");
    EXPECT_EQ(p.shapes.size(), 3u);
    EXPECT_TRUE(p.unknown.empty());
    EXPECT_EQ(p.legacy, (std::vector<std::string>{"N", "modal D"}));
}

// The writer was made without a look at this reader, and the other way round.
TEST(FabricationRead, ReadsWhatWeWrite) {
    namespace out = gerber_out;
    constexpr Length mm = planar::kPerMm;
    out::Layer layer;
    out::Attributes signal{out::Use::SmdPad, "A,B*%", "U1", "1", ""};
    const Point size{3 * mm, 2 * mm};
    layer.objects.push_back(out::Region{Area::rectangle({}, {60 * mm, 20 * mm}).subtract(Area::circle({50 * mm, 10 * mm}, 3 * mm)),
                                        {}});
    out::Attributes clear;
    clear.clear = true;
    layer.objects.push_back(out::Stroke{{0, 5 * mm}, {40 * mm, 15 * mm}, mm, {}, false, clear});
    layer.objects.push_back(out::Flash{out::Circle{2 * mm}, {5 * mm, 30 * mm}, 0, signal});
    layer.objects.push_back(out::Flash{out::Rectangle{size}, {10 * mm, 30 * mm}, 30, signal});
    layer.objects.push_back(out::Flash{out::Obround{size}, {15 * mm, 30 * mm}, 45, signal});
    layer.objects.push_back(out::Flash{out::Rounded{size, mm / 2}, {20 * mm, 30 * mm}, 90, signal});
    layer.objects.push_back(out::Flash{out::Polygon{{{0, 0}, {2 * mm, 0}, {0, mm}}}, {25 * mm, 30 * mm}, 0, signal});
    layer.objects.push_back(out::Stroke{{30 * mm, 30 * mm}, {34 * mm, 30 * mm}, mm, Point{32 * mm, 30 * mm}, true});
    layer.objects.push_back(out::Stroke{{40 * mm, 30 * mm}, {40 * mm, 30 * mm}, mm, Point{42 * mm, 30 * mm}, false});

    const auto p = gerber(out::write(layer));
    EXPECT_TRUE(p.unknown.empty());
    EXPECT_TRUE(p.legacy.empty());
    EXPECT_EQ(p.file.at(".FileFunction").front(), "Copper");
    const auto pad = std::ranges::find_if(p.shapes, [](const Shape& s) { return s.at == Point{5 * mm, 30 * mm}; });
    ASSERT_NE(pad, p.shapes.end());
    EXPECT_EQ(pad->attributes.at(".N").front(), "A,B*%");
    const auto image = p.polygons();
    const double pi = std::numbers::pi, square = double(mm) * mm;
    const double copper = 60 * 20 - pi * 9 - std::hypot(40., 10.) + pi + 6 + (2 + pi) + (6 - (4 - pi) / 4) + 1 +
                          (2 * pi + pi / 4) + 4 * pi;
    // Of the round ends of the erased track, the half of one that lies past the left edge takes nothing away.
    EXPECT_NEAR(image.area(), square * (copper - pi / 8), square * 0.01);
    EXPECT_FALSE(image.contains({50 * mm, 10 * mm}));
    EXPECT_FALSE(image.contains({20 * mm, 10 * mm}));
    EXPECT_TRUE(image.contains({32 * mm, 32 * mm}));
    EXPECT_FALSE(image.contains({32 * mm, 28 * mm})); // clockwise from left to right goes over the top
}

TEST(FabricationRead, DrillHitsAndSlots) {
    const auto p = drill("M48\n; #@! TF.FileFunction,Plated,1,2,PTH\nMETRIC\nT1C0.8\n%\n"
                         "T1\nG05\nX2.0Y3.5\nG00X2.0Y5.0\nM15\nG01X4.0Y5.0\n"
                         "G02X6.0Y5.0A1.0\nG03X8.0Y5.0A1.0\nM16\nM30\n");
    ASSERT_EQ(p.shapes.size(), 4u);
    EXPECT_EQ(p.shapes[0].at, (Point{2'000'000, 3'500'000}));
    EXPECT_EQ(p.shapes[0].plated, true);
    EXPECT_EQ(p.shapes[1].kind, Shape::Stroke);
    EXPECT_EQ(p.shapes[2].edge.centre, (Point{5'000'000, 5'000'000}));
    EXPECT_TRUE(p.shapes[2].edge.clockwise);
    EXPECT_FALSE(p.shapes[3].edge.clockwise);
    EXPECT_TRUE(p.polygons().contains({3'000'000, 5'000'000}));
}

TEST(FabricationRead, OlderDrillFormats) {
    auto p = drill("M48\nINCH,LZ,00.0000\n;TYPE=NON_PLATED\nT02C0.05\n%\nT02\nX01Y02G85X02Y02\nM30");
    ASSERT_EQ(p.shapes.size(), 1u);
    EXPECT_EQ(p.shapes[0].plated, false);
    EXPECT_EQ(p.shapes[0].edge.start.x, 25'400'000);
    EXPECT_EQ(p.shapes[0].edge.end.x, 50'800'000);
    EXPECT_EQ(p.shapes[0].diameter, 1'270'000);
    p = drill("M48\n;FILE_FORMAT=3:4\nMETRIC,TZ\nT01C1.0\nM95\nT01\nX10000Y0\nR2X10000Y0\nG91\n"
              "X-1000\nM50\nM30");
    ASSERT_EQ(p.shapes.size(), 4u);
    EXPECT_EQ(p.shapes[3].at.x, 2'900'000);
    EXPECT_EQ(p.unknown, std::vector<std::string>{"M50"});
}

TEST(FabricationRead, DrillFilesFoundInPractice) {
    // Header lines for the machine, decimal places left out, and a word that only looks like "PTH".
    auto p = drill("M48\n; DEPTH=1.6\n; FORMAT={-:-/ absolute / metric / decimal}\nFMAT,2\nMETRIC\nT1C0.3\n%\n"
                   "G90\nG05\nT1\nX02500Y-01000\nT0\nM30\n");
    ASSERT_EQ(p.shapes.size(), 1u);
    EXPECT_TRUE(p.unknown.empty());
    EXPECT_FALSE(p.shapes[0].plated);
    EXPECT_EQ(p.shapes[0].at, (Point{2'500'000, -1'000'000}));
    // Whole millimetres of the strict subset stay what they are.
    p = drill("M48\nMETRIC\nT1C0.3\nT2C1\n%\nT1\nX25Y-10\nM30\n");
    EXPECT_EQ(p.shapes.at(0).at, (Point{25'000'000, -10'000'000}));
    EXPECT_EQ(p.shapes[0].diameter, 300'000);
    EXPECT_TRUE(p.legacy.empty());
    // Without a header the tool is taken as it is named.
    p = drill("; TYPE: PTH\nM71\nT1C0.8\nG81\nX1.5Y2.5\nM30\n");
    EXPECT_EQ(p.shapes.at(0).diameter, 800'000);
    EXPECT_EQ(p.shapes[0].plated, true);
}

TEST(FabricationRead, LargeLayer) {
    EXPECT_TRUE(bench::completeLayer(gerber(bench::layerSample())));
}

TEST(FabricationRead, BadData) {
    for (const auto* text : {"", "M02", "%MOMM*", "%MOMM*%D99*M02*", "G36*M02*",
                             "%SRX999999Y999999I1J1*%M02*", "%MOMM*%%ABD40*%M02*",
                             "%MOMM*%%AMBad*1,1,2/0,1,1*%%ADD15Bad*%M02*",
                             "%MOMM*%%AMBad*1,1,(((1,0,0*%%ADD15Bad*%M02*",
                             "%TF.Key,\\uZ010*%M02*", "%FSLAX36Y36*%X1Y1D01*M02*"}) {
        EXPECT_THROW(gerber(text), std::exception) << text;
    }
    for (const auto* text : {"M48", "METRIC\nT2\nX2Y0\nM30", "T01C2\nM30", "M15\nM30",
                             "METRIC\nT2C0\nM30", "INCH\nT1C1\nT1\nX2Y2G85\nM30"}) {
        EXPECT_THROW(drill(text), std::exception);
    }
    const auto demo = metric + "%ADD17C,1*%D17*X100Y200D03*M02*";
    std::mt19937 random(111);
    for (int i = 0; i < 1000; ++i) {
        std::string data = i % 2 ? demo : "M48\nMETRIC\nT1C1.3\n%\nT1\nX2.5Y4.2\nM30\n";
        const auto at = random() % data.size();
        if (random() % 2) data.resize(at);
        else data[at] = char(random() % 128);
        try {
            const auto result = i % 2 ? gerber(data) : drill(data);
            result.polygons();
        } catch (const std::exception& error) {
            EXPECT_NE(*error.what(), '\0');
        }
    }
}

} // namespace
} // namespace bl::fabrication::read
