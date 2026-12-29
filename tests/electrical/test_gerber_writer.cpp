#include "bench/GerberModel.h"
#include "bl/Version.h"
#include "fabrication/Gerber.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <limits>

namespace bl::fabrication::gerber {
namespace {

const auto software = std::string("%TF.GenerationSoftware,BrokenLiquid,BrokenLiquid,") + kVersion + "*%\n";
const std::string header = software +
    "%TF.Part,Single*%\n%TF.FileFunction,Copper,L1,Top*%\n%TF.FilePolarity,Positive*%\n%TF.SameCoordinates*%\n"
    "%FSLAX46Y46*%\n%MOMM*%\n";

size_t occurrences(const std::string& text, std::string_view key) {
    size_t count = 0;
    for (size_t i = 0; (i = text.find(key, i)) != text.npos; i += key.size()) ++count;
    return count;
}

TEST(FabricationGerber, EmptyAndOnePad) {
    Layer l;
    EXPECT_EQ(write(l), header + "G75*\nM02*\n");
    l.objects.emplace_back(Flash{Rectangle{{1'500'000, 200'001}}, {-12, 800'000}, 90,
                                 {Use::SmdPad, "Sense", "U1", "8", "Input"}});
    EXPECT_EQ(write(l), header +
        "%TA.AperFunction,SMDPad,CuDef*%\n"
        "%ADD10R,1.500000X0.200001*%\n%TD*%\nG75*\n"
        "%TO.N,Sense*%\n%TO.P,U1,8,Input*%\nD10*\n%LR90*%\nX-12Y800000D03*\n%TD*%\nM02*\n");
}

TEST(FabricationGerber, RotationPolarityAndToolSharing) {
    Layer l;
    l.file = {LayerKind::Copper, Side::Inner, 2, false};
    l.part = Part::Array;
    l.creationDate = "2026-06-01T14:15:16+01:00";
    l.objects.emplace_back(Flash{Circle{600'000}, {0, 0}, 0, {Use::ViaPad}});
    l.objects.emplace_back(Flash{Obround{{800'000, 300'000}}, {0, 30}, -45,
                                 {Use::None, {}, {}, {}, {}, true}});
    l.objects.emplace_back(Flash{Circle{600'000}, {0, 40}, 0, {Use::ComponentPad}});
    l.objects.emplace_back(Flash{Circle{600'000}, {0, 60}, 0, {Use::ViaPad}});
    const auto file = write(l);
    EXPECT_EQ(file, software +
        "%TF.Part,Array*%\n%TF.FileFunction,Copper,L2,Inr*%\n%TF.FilePolarity,Positive*%\n%TF.SameCoordinates*%\n"
        "%TF.CreationDate,2026-06-01T14:15:16+01:00*%\n%FSLAX46Y46*%\n%MOMM*%\n"
        "%TA.AperFunction,ViaPad*%\n%ADD10C,0.600000*%\n%TD*%\n"
        "%ADD11O,0.800000X0.300000*%\n"
        "%TA.AperFunction,ComponentPad*%\n%ADD12C,0.600000*%\n%TD*%\nG75*\n"
        "D10*\nX0Y0D03*\nD11*\n%LPC*%\n%LR-45*%\nX0Y30D03*\n"
        "D12*\n%LPD*%\n%LR0*%\nX0Y40D03*\nD10*\nX0Y60D03*\nM02*\n");
    EXPECT_EQ(write(l), file);
}

TEST(FabricationGerber, MacroShapes) {
    Layer l;
    const Polygon triangle{{{0, 0}, {1'000'000, 0}, {0, 1'000'000}}};
    l.objects.emplace_back(Flash{triangle, {0, 0}});
    l.objects.emplace_back(Flash{triangle, {2, 3}, 15});
    l.objects.emplace_back(Flash{Rounded{{1'000'001, 700'000}, 200'000}, {-1, 2}});
    const auto text = write(l);
    EXPECT_EQ(text, header +
        "%AMM10*\n4,1,3,0.000000,0.000000,1.000000,0.000000,0.000000,1.000000,0.000000,0.000000,0*\n%\n"
        "%ADD10M10*%\n"
        "%AMM11*\n21,1,0.600001,0.700000,0,0,0*\n21,1,1.000001,0.300000,0,0,0*\n"
        "1,1,0.400000,-0.600001/2,-0.300000/2,0*\n1,1,0.400000,-0.600001/2,0.300000/2,0*\n"
        "1,1,0.400000,0.600001/2,-0.300000/2,0*\n1,1,0.400000,0.600001/2,0.300000/2,0*\n%\n"
        "%ADD11M11*%\nG75*\nD10*\nX0Y0D03*\n%LR15*%\nX2Y3D03*\nD11*\n%LR0*%\nX-1Y2D03*\nM02*\n");
}

TEST(FabricationGerber, PolygonAboveMacroLimitUsesABlock) {
    Polygon polygon;
    for (int i = 0; i < 5001; ++i) polygon.vertices.push_back({i * 10, i % 2});
    polygon.vertices.push_back({50'000, 20});
    polygon.vertices.push_back({0, 20});
    Layer layer;
    layer.objects.emplace_back(Flash{polygon, {}});
    const auto file = write(layer);
    EXPECT_NE(file.find("%ABD10*%"), file.npos);
    EXPECT_NE(file.find("G37*\n%AB*%"), file.npos);
    EXPECT_EQ(occurrences(file, "D01*"), polygon.vertices.size());
}

TEST(FabricationGerber, ArcsInEachQuadrantAndWholeTurns) {
    Layer l;
    l.file.kind = LayerKind::Profile;
    const Point c{20, 10}, e{30, 10}, n{20, 20}, w{10, 10}, s{20, 0};
    for (const auto [a, b] : {std::pair{e, n}, {n, w}, {w, s}, {s, e}, {e, e}}) {
        l.objects.emplace_back(Stroke{a, b, 0, c, false, {Use::Profile}});
    }
    l.objects.emplace_back(Stroke{n, n, 0, c, true, {Use::Profile}});
    l.objects.emplace_back(Stroke{n, e, 0, {}, false, {Use::Profile}});
    EXPECT_EQ(write(l), software +
        "%TF.Part,Single*%\n%TF.FileFunction,Profile,NP*%\n%TF.FilePolarity,Positive*%\n%TF.SameCoordinates*%\n"
        "%FSLAX46Y46*%\n%MOMM*%\n%TA.AperFunction,Profile*%\n%ADD10C,0.000000*%\n%TD*%\n"
        "G75*\nD10*\nX30Y10D02*\nG03*\nX20Y20I-10J0D01*\n"
        "X20Y20D02*\nG03*\nX10Y10I0J-10D01*\n"
        "X10Y10D02*\nG03*\nX20Y0I10J0D01*\n"
        "X20Y0D02*\nG03*\nX30Y10I0J10D01*\n"
        "X30Y10D02*\nG03*\nX30Y10I-10J0D01*\n"
        "X20Y20D02*\nG02*\nX20Y20I0J-10D01*\n"
        "X20Y20D02*\nG01*\nX30Y10D01*\nM02*\n");
}

TEST(FabricationGerber, RegionsHolesAndIsland) {
    using planar::Area;
    const auto outer = Area::rectangle({0, 0}, {100, 90});
    const auto cut = Area::rectangle({10, 20}, {40, 60});
    Layer l;
    l.objects.emplace_back(Region{outer.subtract(cut)});
    EXPECT_EQ(write(l), header +
        "G75*\n%TA.AperFunction,Conductor*%\n"
        "G01*\nG36*\nX0Y0D02*\nX100Y0D01*\nX100Y90D01*\nX0Y90D01*\nX0Y0D01*\nG37*\n"
        "%LPC*%\nG01*\nG36*\nX10Y20D02*\nX10Y60D01*\nX40Y60D01*\nX40Y20D01*\nX10Y20D01*\n"
        "G37*\n%TD*%\nM02*\n");
    const auto area = outer.subtract(cut).joined(Area::rectangle({12, 24}, {16, 26}));
    l.objects = {Region{area}};
    EXPECT_EQ(occurrences(write(l), "%LPD*%"), 1u);
    EXPECT_EQ(occurrences(write(l), "G36*"), 3u);
}

TEST(FabricationGerber, InternationalAttributes) {
    Layer l;
    l.objects.emplace_back(Flash{Circle{200'000}, {}, 0, {Use::ComponentPad, "Δ,*%\\\n", "接点", "2,3"}});
    l.objects.emplace_back(Flash{Circle{200'000}, {}, 0, {Use::ComponentPad, {}, "A*B"}});
    const auto data = write(l);
    EXPECT_NE(data.find("%TO.N,Δ\\u002C\\u002A\\u0025\\u005C\\u000A*%\n"), data.npos);
    EXPECT_NE(data.find("%TO.P,接点,2\\u002C3*%\n"), data.npos);
    EXPECT_NE(data.find("%TO.C,A\\u002AB*%\n"), data.npos);
}

// Thousands of tracks of one net say its name once.
TEST(FabricationGerber, AttributesAreWrittenWhenTheyChange) {
    Layer l;
    const auto track = [](Length y, std::optional<std::string> net) {
        return Stroke{{0, y}, {10, y}, 100'000, {}, false, {Use::Conductor, std::move(net)}};
    };
    l.objects = {track(0, "A"), track(1, "A"), track(2, "B"), track(3, {}), track(4, "B")};
    EXPECT_EQ(write(l), header +
        "%TA.AperFunction,Conductor*%\n%ADD10C,0.100000*%\n%TD*%\nG75*\n"
        "%TO.N,A*%\nD10*\nX0Y0D02*\nG01*\nX10Y0D01*\nX0Y1D02*\nG01*\nX10Y1D01*\n"
        "%TD*%\n%TO.N,B*%\nX0Y2D02*\nG01*\nX10Y2D01*\n"
        "%TD*%\nX0Y3D02*\nG01*\nX10Y3D01*\n"
        "%TO.N,B*%\nX0Y4D02*\nG01*\nX10Y4D01*\n%TD*%\nM02*\n");
}

TEST(FabricationGerber, JobMetadata) {
    const Job job{{50'000'000, 37'500'000}, 1'600'000, "ENIG",
                  {{"Copper", 35'000}, {"Dielectric", 1'530'000, "Core"}, {"Copper", 35'000}},
                  {{"front.gbr", {}}, {"rear.gbr", {LayerKind::Copper, Side::Bottom, 2}},
                   {"mask.gbr", {LayerKind::Mask, Side::Bottom, 0, true}}}, "2026-02-10T12:00:00Z"};
    const auto data = writeJob(job);
    EXPECT_EQ(data, writeJob(job));
    const auto j = nlohmann::json::parse(data);
    EXPECT_EQ(j.at("Header").at("GenerationSoftware").at("Application"), "BrokenLiquid");
    EXPECT_EQ(j.at("Header").at("GenerationSoftware").at("Version"), kVersion);
    EXPECT_EQ(j.at("GeneralSpecs").at("Size").at("Y"), 37.5);
    EXPECT_EQ(j.at("GeneralSpecs").at("LayerNumber"), 2);
    EXPECT_EQ(j.at("GeneralSpecs").at("BoardThickness"), 1.6);
    EXPECT_EQ(j.at("GeneralSpecs").at("Finish"), "ENIG");
    EXPECT_EQ(j.at("MaterialStackup").at(1).at("Thickness"), 1.53);
    EXPECT_EQ(j.at("FilesAttributes").at(1).at("FileFunction"), "Copper,L2,Bot");
    EXPECT_EQ(j.at("FilesAttributes").at(2).at("FilePolarity"), "Negative");
}

TEST(FabricationGerber, LargeLayers) {
    Layer l;
    for (int i = 0; i < 10'000; ++i) l.objects.emplace_back(Flash{Circle{50'000}, {i * 60'000, 0}});
    const auto data = write(l);
    EXPECT_EQ(occurrences(data, "%ADD"), 1u);
    EXPECT_EQ(occurrences(data, "D03*"), 10'000u);
    EXPECT_TRUE(bench::allStrokes(write(bench::strokeLayer())));
}

TEST(FabricationGerber, LegendStrokesDoNotClaimCopper) {
    Layer l;
    l.file.kind = LayerKind::Legend;
    l.objects = {Stroke{{0, 0}, {1, 1}, 500}};
    const auto text = write(l);
    EXPECT_NE(text.find("Legend,Top"), text.npos);
    EXPECT_EQ(text.find("Conductor"), text.npos);
}

TEST(FabricationGerber, BadInputs) {
    Layer l;
    l.objects = {Flash{Rounded{{3, 5}, 2}, {}}};
    EXPECT_THROW(write(l), std::invalid_argument);
    l.objects = {Flash{Circle{20}, {std::numeric_limits<Length>::min(), 0}}};
    EXPECT_THROW(write(l), std::invalid_argument);
    l.objects = {Stroke{{10, 0}, {0, 5}, 100, Point{}}};
    EXPECT_THROW(write(l), std::invalid_argument);
    l.objects = {Flash{Circle{100}, {}, 0, {Use::ComponentPad, "\xff"}}};
    EXPECT_THROW(write(l), std::invalid_argument);
    l.objects.clear();
    l.creationDate = "2026-01-01T00:00:00";
    EXPECT_THROW(write(l), std::invalid_argument);
}

} // namespace
} // namespace bl::fabrication::gerber
