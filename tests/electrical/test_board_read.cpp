#include "bench/BoardRead.h"
#include "board/read/BoardFile.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>

namespace bl::board::read {
namespace {

TEST(BoardRead, BracketsAndLocations) {
    const auto node = parse("\xEF\xBB\xBF; header\n(key -1.5 +.12 3e-2 word \"A\\\"B\\\\C\" (entry 0))");
    ASSERT_EQ(node.children.size(), 6u);
    EXPECT_EQ(node.children[0].where.line, 2u);
    EXPECT_EQ(node.children[0].where.column, 6u);
    EXPECT_EQ(node.children[0].number(), -1.5);
    EXPECT_EQ(node.children[1].number(), .12);
    EXPECT_EQ(node.children[2].number(), .03);
    EXPECT_EQ(node.children[3].kind, Expression::Word);
    EXPECT_EQ(node.children[4].value, "A\"B\\C");
    EXPECT_EQ(node.children[5].kind, Expression::List);
    try {
        readBoard("(board_pcb\n (general (thickness bad)))");
        FAIL() << "Expected a location";
    } catch (const Error& e) {
        EXPECT_EQ(e.where.line, 2u);
        EXPECT_EQ(e.where.column, 22u);
        EXPECT_NE(std::string(e.what()).find("column 22"), std::string::npos);
    }
}

TEST(BoardRead, PartsPinsAndModels) {
    const auto file = readBoard(R"((board_pcb (version 20240108)
      (general (thickness 1.600001)) (layers (0 "F.Cu" signal "Front") (31 "B.Cu" signal))
      (net 7 "Channel A")
      (footprint "Trial:Pair" (uuid "part-28") (layer "B.Cu") (at 42.5 11 -90)
        (property "Reference" "J1") (property "Value" "Probe")
        (pad "01" thru_hole oval (at -1.2 0 90) (size 2 3)
          (drill oval 1 2 (offset 0.01 0)) (layers "*.Cu" "*.Mask")
          (net 7 "Channel A") (pinfunction "Sense") (pintype "input") (uuid "first"))
        (pad "2" smd roundrect (at 1 0) (size 2 1) (roundrect_rratio 0.25) (layers "B.Cu"))
        (pad "3" smd custom (at 3 0) (size 1 1) (layers "B.Cu")
          (primitives (gr_line (start 0 0) (end 1 1) (width 1))))
        (model "Case body.step" (offset (xyz -1 0 2.5)) (scale (xyz 1 2 1)) (rotate (xyz 90 0 180))))
      (footprint "Hole" (at 0 0) (pad "" np_thru_hole circle
        (at 0 0) (size 3 3) (drill 3) (layers "*.Cu")))))");
    EXPECT_EQ(file.version, "20240108");
    EXPECT_EQ(file.thickness, 1'600'001);
    ASSERT_EQ(file.layers.size(), 2u);
    EXPECT_EQ(file.layers[0].alias, "Front");
    ASSERT_EQ(file.parts.size(), 2u);
    const auto& p = file.parts[0];
    EXPECT_TRUE(p.bottom);
    EXPECT_EQ(p.id, "part-28");
    EXPECT_EQ(p.reference, "J1");
    EXPECT_EQ(p.value, "Probe");
    EXPECT_EQ(p.place.at, (Point{42'500'000, 11'000'000}));
    EXPECT_EQ(p.place.angle, -90);
    ASSERT_EQ(p.models.size(), 1u);
    EXPECT_EQ(p.models[0].name, "Case body.step");
    EXPECT_EQ(p.models[0].offset[2], 2'500'000);
    EXPECT_EQ(p.models[0].scale[1], 2);
    EXPECT_EQ(p.models[0].rotation[2], 180);
    ASSERT_EQ(p.pads.size(), 3u);
    const auto& pad = p.pads.front();
    EXPECT_EQ(pad.id, "first");
    EXPECT_EQ(pad.number, "01");
    EXPECT_EQ(pad.pinFunction, "Sense");
    EXPECT_EQ(pad.pinType, "input");
    EXPECT_EQ(pad.net.id, "7");
    EXPECT_EQ(pad.place.at.x, -1'200'000);
    EXPECT_EQ(pad.layers.size(), 2u);
    ASSERT_TRUE(pad.hole);
    EXPECT_EQ(pad.hole->size.y, 2'000'000);
    EXPECT_EQ(pad.offset.x, 10'000);
    EXPECT_EQ(p.pads[1].roundRatio, 0.25);
    EXPECT_EQ(p.pads[2].primitives.size(), 1u);
    ASSERT_EQ(file.mountingHoles.size(), 1u);
    EXPECT_EQ(file.mountingHoles.front().part, 1u);
    EXPECT_TRUE(file.skipped.empty());
}

TEST(BoardRead, LegacyAndUnknownEntries) {
    const auto file = readBoard(R"((other_pcb (version 3)
      (module Trial (layer bottom_side.Cu) (tstamp C311) (at 10 20)
        (fp_text reference R9 (at 0 0) (layer B.SilkS))
        (fp_text value 47k (at 0 1) (layer B.SilkS) hide)
        (model package.step (at (xyz 0 0 0.1))) (new_key 4))
      (net_class Thin "Control" (trace_width 0.1) (clearance 0.15) (add_net Input))
      (extra (children 1 2)) (extra "extra"))
    )");
    ASSERT_EQ(file.parts.size(), 1u);
    const auto& part = file.parts.front();
    EXPECT_EQ(part.reference, "R9");
    EXPECT_EQ(part.value, "47k");
    EXPECT_EQ(part.id, "C311");
    EXPECT_TRUE(part.bottom);
    ASSERT_EQ(part.texts.size(), 2u);
    EXPECT_TRUE(part.texts.back().hidden);
    ASSERT_EQ(part.models.size(), 1u);
    EXPECT_EQ(part.models[0].offset[2], 2'540'000);
    ASSERT_EQ(file.classes.size(), 1u);
    EXPECT_EQ(file.classes[0].sizes.at("trace_width"), 100'000);
    EXPECT_EQ(file.classes[0].members, (std::vector<std::string>{"Input"}));
    EXPECT_EQ(file.skippedCount(), 3u);
    EXPECT_EQ(file.skipped.at("extra"), 2u);
    EXPECT_EQ(file.skipped.at("new_key"), 1u);
}

// What a program writes beside the board itself: settings, notes and looks. Only the two lines on
// the legend and the dimension are really missing from what was read.
TEST(BoardRead, SettingsAreNotReportedAsLeftOut) {
    const auto file = readBoard(R"((board_pcb (version 20241229) (generator "trial") (generator_version "9.0")
      (general (thickness 1.6) (legacy_teardrops no)) (paper "A4") (title_block (title "Trial"))
      (layers (0 "F.Cu" signal)) (setup (pad_to_mask_clearance 0) (stackup (layer "F.Cu" (type "copper"))))
      (net 0 "") (net 1 "Sense")
      (footprint "Trial:Tab" (locked yes) (layer "F.Cu") (uuid "one") (at 5 6 90) (descr "Tab") (tags "tab")
        (property "Reference" "J3" (at 0 -2 90) (unlocked yes) (layer "F.SilkS") (hide yes) (uuid "two")
          (effects (font (size 1 1) (thickness 0.15) (bold yes)) (justify left)))
        (path "/abc") (sheetname "/") (sheetfile "trial.sch") (attr smd exclude_from_bom)
        (fp_line (start 0 0) (end 1 0) (stroke (width 0.1) (type solid)) (layer "F.SilkS") (uuid "three"))
        (fp_line (start 1 0) (end 1 1) (stroke (width 0.1) (type solid)) (layer "F.SilkS") (uuid "four"))
        (pad "1" smd rect (at 0 0 90) (size 2 1) (drill (offset 0.5 0)) (layers "F.Cu" "F.Paste") (net 1 "Sense")
          (solder_mask_margin 0.05) (thermal_bridge_angle 45) (teardrops (enabled no)) (uuid "five"))
        (pad "2" smd custom (at 3 0 90) (size 0.5 0.5) (layers "F.Cu") (options (clearance outline) (anchor rect))
          (primitives (gr_poly (pts (xy 0 0) (xy 1 0) (xy 1 1)) (width 0) (fill yes))))
        (embedded_fonts no))
      (gr_rect (start 0 0) (end 20 10) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts") (uuid "six"))
      (dimension (type aligned) (layer "Dwgs.User") (pts (xy 0 0) (xy 20 0)) (height -3))
      (segment (start 1 1) (end 2 1) (width 0.2) (locked yes) (layer "F.Cu") (net 1) (uuid "seven"))
      (via (at 2 1) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (free yes) (tenting front back) (net 1) (uuid "eight"))
      (zone (net 0) (net_name "") (layers "F&B.Cu") (uuid "nine") (name "No copper") (hatch edge 0.5)
        (connect_pads (clearance 0)) (min_thickness 0.25) (filled_areas_thickness no)
        (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
        (fill (thermal_gap 0.5) (thermal_bridge_width 0.5) (island_removal_mode 1) (radius 1))
        (polygon (pts (xy 1 1) (xy 3 1) (xy 3 3))))
      (embedded_fonts no)))");
    EXPECT_EQ(file.skipped, (std::map<std::string, size_t>{{"dimension", 1}, {"fp_line", 2}}));
    ASSERT_EQ(file.parts.size(), 1u);
    const auto& pads = file.parts[0].pads;
    ASSERT_EQ(pads.size(), 2u);
    EXPECT_FALSE(pads[0].hole);
    EXPECT_EQ(pads[0].offset, (Point{500'000, 0}));
    EXPECT_EQ(pads[1].anchor, "rect");
    ASSERT_EQ(file.zones.size(), 1u);
    EXPECT_TRUE(file.zones[0].keepout);
    EXPECT_FALSE(file.zones[0].fillRequested);
    EXPECT_EQ(file.zones[0].forbidden, (std::vector<std::string>{"tracks", "vias", "copperpour"}));
}

TEST(BoardRead, NameOnlyNetsAndNumericLookingIds) {
    const auto file = readBoard(R"((board_pcb (version 20260101) (net "Ready")
      (footprint Header (layer F.Cu) (at 2.25 -1) (tstamp 005E9876)
        (property "Reference" "HDR1")
        (pad 1 thru_hole circle (at 0 0) (size 2 2) (drill 1) (layers *.Cu) (net "Ready")))))");
    ASSERT_EQ(file.parts.size(), 1u);
    EXPECT_EQ(file.parts.front().id, "005E9876");
    EXPECT_TRUE(file.mountingHoles.empty());
    ASSERT_EQ(file.parts.front().pads.size(), 1u);
    EXPECT_EQ(file.parts.front().pads.front().net.name, "Ready");
    ASSERT_EQ(file.nets.size(), 1u);
    EXPECT_TRUE(file.nets.front().id.empty());
}

TEST(BoardRead, CopperAndText) {
    const auto file = readBoard(R"((board_pcb
      (segment (start 1 0) (end 2 0) (width 0.21) (layer F.Cu) (net 8) (tstamp s))
      (arc (start 2 0) (mid 3 1) (end 2 2) (width 0.21) (layer F.Cu) (net 8) (uuid a))
      (via blind (at 2 2) (size 1) (drill 0.4) (layers F.Cu In1.Cu) (net 8) (uuid v))
      (zone (net 8) (net_name "Sense") (layers F.Cu B.Cu) (fill yes)
        (polygon (pts (xy 0 0) (xy 5 0) (xy 2 5)))
        (filled_polygon (layer B.Cu) (pts (xy 1 1) (xy 4 1) (xy 2 3))))
      (zone (layer F.Cu) (polygon (pts (xy 0 0) (arc (start 1 0) (mid 2 1) (end 1 2)))))
      (zone (layer B.Cu) (fill_segments (pts (xy 0 0) (xy 1 2))))
      (gr_text "Signal" (at 1 2 45) (layer F.SilkS) (effects (font (size 1 1) (thickness 0.1))))))");
    ASSERT_EQ(file.tracks.size(), 2u);
    EXPECT_EQ(file.tracks[0].width, 210'000);
    EXPECT_EQ(file.tracks[0].path.id, "s");
    EXPECT_EQ(file.tracks[1].path.mid, (Point{3'000'000, 1'000'000}));
    ASSERT_EQ(file.vias.size(), 1u);
    EXPECT_EQ(file.vias[0].type, "blind");
    EXPECT_EQ(file.vias[0].drill, 400'000);
    EXPECT_EQ(file.vias[0].net.id, "8");
    ASSERT_EQ(file.zones.size(), 3u);
    EXPECT_TRUE(file.zones[0].fillRequested);
    EXPECT_EQ(file.zones[0].net.name, "Sense");
    ASSERT_EQ(file.zones[0].filled.size(), 1u);
    EXPECT_EQ(file.zones[0].filled[0].layer, "B.Cu");
    EXPECT_TRUE(file.zones[1].filled.empty());
    ASSERT_EQ(file.zones[1].outlines.size(), 1u);
    EXPECT_EQ(file.zones[1].outlines.front().edges.size(), 3u);
    EXPECT_EQ(file.zones[2].fillSegments.size(), 1u);
    ASSERT_EQ(file.texts.size(), 1u);
    EXPECT_EQ(file.texts[0].place.angle, 45);
    EXPECT_EQ(file.texts[0].width, 100'000);
    EXPECT_TRUE(file.skipped.empty());
}

TEST(BoardRead, LooseEdgesCutoutsAndGaps) {
    const std::string input = R"((board_pcb
      (gr_circle (center 4 5) (end 5 5) (layer Edge.Cuts))
      (gr_line (start 0 0) (end 10 0) (layer Edge.Cuts))
      (gr_line (start 0 10) (end 0 0) (layer Edge.Cuts))
      (gr_line (start 0 10) (end 10 10) (layer Edge.Cuts))
      (gr_arc (start 10 10) (mid 15 5) (end 10.0005 0) (layer Edge.Cuts) (uuid arc1))
      (footprint Slot (at 12 5 90)
        (fp_rect (start -1 0) (end 1 1) (layer Edge.Cuts)))))";
    const auto file = readBoard(input);
    ASSERT_EQ(file.outline.size(), 3u);
    EXPECT_TRUE(file.outline[0].cutout);
    EXPECT_FALSE(file.outline[1].cutout);
    EXPECT_TRUE(file.outline[2].cutout);
    const auto& path = file.outline[1].edges;
    ASSERT_EQ(path.size(), 4u);
    EXPECT_EQ(path[1].id, "arc1");
    EXPECT_EQ(path[1].start, path[0].end);
    EXPECT_EQ(path[1].end, path[2].start);
    EXPECT_EQ(file.outline[2].edges[0].start, (Point{12'000'000, 6'000'000}));
    try {
        readBoard(input, 100);
        FAIL() << "The gap should have been reported";
    } catch (const Error& e) {
        EXPECT_EQ(e.where.line, 3u);
        EXPECT_NE(std::string(e.what()).find("10000000, 0"), std::string::npos);
    }
}

TEST(BoardRead, CentreAndSweepArc) {
    const auto file = readBoard(R"((board_pcb
      (gr_arc (start 0 0) (end 2 0) (angle 180) (layer Edge.Cuts))
      (gr_line (start -2 0) (end 2 0) (layer Edge.Cuts))))");
    ASSERT_EQ(file.outline.size(), 1u);
    const auto& arc = file.outline.front().edges.front();
    EXPECT_EQ(arc.mid, (Point{0, 2'000'000}));
    EXPECT_EQ(arc.end, (Point{-2'000'000, 0}));
}

TEST(BoardRead, TwoRevisionsAndLargeBoard) {
    const auto data = std::filesystem::path(__FILE__).parent_path() / "data";
    const auto a = openBoard(data / "board-30-a.board_pcb");
    const auto b = openBoard(data / "board-30-b.board_pcb");
    ASSERT_EQ(a.parts.size(), 30u);
    ASSERT_EQ(b.parts.size(), 30u);
    EXPECT_EQ(a.mountingHoles.size(), 2u);
    EXPECT_EQ(a.outline.size(), 2u);
    EXPECT_EQ(a.parts[2].id, b.parts[2].id);
    EXPECT_NE(a.parts[2].place.at, b.parts[2].place.at);
    EXPECT_NE(a.parts[3].place.angle, b.parts[3].place.angle);
    EXPECT_NE(a.parts[29].id, b.parts[29].id);
    // The connector's pins are beside its middle, on the edge of the board.
    ASSERT_EQ(a.parts[2].pads.size(), 2u);
    EXPECT_EQ(a.parts[2].pads[0].place.at, (Point{-1'270'000, 0}));
    EXPECT_EQ(a.parts[2].pads[0].place.angle, 90);
    for (const auto& file : {&a, &b}) {
        for (const auto& part : file->parts) {
            for (const auto& pad : part.pads) EXPECT_LT(std::abs(pad.place.at.x) + std::abs(pad.place.at.y), 5'000'000);
        }
    }
    EXPECT_TRUE(bench::allPartsRead(readBoard(bench::boardText(500))));
}

TEST(BoardRead, DamagedInput) {
    for (std::string_view bad : {"", "()", "(wrong)", "(board_pcb))", "(board_pcb (x 1)",
                                 "(board_pcb \"unterminated)", "(board_pcb (general (thickness -2)))",
                                 "(board_pcb (via (at 1e309 0) (size 1)))",
                                 "(board_pcb (via (at 1e30 0) (size 1)))",
                                 "(board_pcb (footprint))", "(board_pcb (segment (start 1 2)))",
                                 "(board_pcb (gr_arc (layer Edge.Cuts) (start 1 0) (end 0 1)))",
                                 "(board_pcb (zone (polygon (pts))))"}) {
        EXPECT_THROW(readBoard(bad), Error) << bad;
    }
    std::string deep = "(board_pcb ";
    for (int i = 0; i < 5000; ++i) deep += "(nested ";
    EXPECT_THROW(readBoard(deep + std::string(5001, ')')), Error);

    // Seeded damage may still form a valid file. It must either open or give a precise error.
    std::mt19937 rng(108);
    const auto sample = bench::boardText(5);
    int rejected = 0;
    for (int i = 0; i < 1000; ++i) {
        auto text = sample;
        const auto pos = rng() % text.size();
        switch (i % 4) {
        case 0: text.resize(pos); break;
        case 1: text[pos] = static_cast<char>(rng() % 256); break;
        case 2: text.insert(pos, ")("); break;
        case 3: text.erase(pos, 1 + rng() % 24); break;
        }
        try {
            readBoard(text);
        } catch (const Error& e) {
            ++rejected;
            ASSERT_GT(e.where.line, 0u);
            ASSERT_GT(e.where.column, 0u);
        }
    }
    EXPECT_GE(rejected, 250);
}

} // namespace
} // namespace bl::board::read
