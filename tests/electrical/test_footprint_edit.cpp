#include "bench/FootprintGrid.h"
#include "ui/board/FootprintPage.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <numbers>

using namespace bl;
using namespace bl::board;

namespace {

TEST(BoardFootprintEdit, EveryShapeAndLayerRoundTrips) {
    FootprintEdit edit("Test");
    edit.change([](Footprint& f) {
        for (auto shape : {PadShape::Rectangle, PadShape::Circle, PadShape::Obround, PadShape::Rounded,
                           PadShape::Polygon}) {
            Pad p{.number = QString::number(f.pads.size() + 1),
                  .shape = shape,
                  .at = {f.pads.size() * 2000000, 0}};
            if (shape == PadShape::Polygon)
                p.outline = {{-500000, -500000}, {500000, -500000}, {0, 500000}};
            else
                p.size = {1000000, 1000000};
            if (shape == PadShape::Rounded)
                p.corner = 200000;
            if (shape == PadShape::Obround)
                p.hole = Hole{300000, 600000, false};
            if (shape == PadShape::Circle)
                p.hole = Hole{300000, 300000};
            p.mask = 10000;
            p.hasPaste = false;
            f.pads << p;
        }
        f.prints << Print{{LayerKind::Silkscreen}, PrintLine{{-500000, 1000000}, {500000, 1000000}, 150000}}
                 << Print{{LayerKind::Notes}, PrintArc{{}, 2000000, 150000, 30, 180}}
                 << Print{{LayerKind::Paste}, PrintArea{{{0, 0}, {200000, 0}, {0, 200000}}}}
                 << Print{{LayerKind::Silkscreen, true},
                          PrintText{{0, -2000000}, "Test", 1000000, 120000, 45}};
        f.pinOne = Point{0, 1000000};
        f.courtyard = {{-2000000, -3000000}, {10000000, -3000000}, {10000000, 3000000}, {-2000000, 3000000}};
        f.body.offset[2] = .4;
        f.body.turn[0] = 90;
    });
    QTemporaryDir folder;
    const QString path = folder.filePath("test.json");
    edit.save(path);
    FootprintEdit opened("Empty");
    opened.open(path);
    EXPECT_EQ(opened.work(), edit.work());
    ASSERT_TRUE(opened.undo());
    EXPECT_TRUE(opened.drawing().pads.empty());
    ASSERT_TRUE(opened.redo());
    EXPECT_EQ(opened.work(), edit.work());
}

TEST(BoardFootprintEdit, CanvasPicksOnlyVisibleLandAndSnapsAMove) {
    FootprintEdit edit("Pick");
    Pad p{.shape = PadShape::Circle, .size = {1000000, 1000000}};
    p.mask = 200000;
    p.hasPaste = false;
    edit.pattern(p, {.columns = 2, .pitch = {2000000, 0}});
    ui::FootprintPage page(edit);
    page.rebuild();
    const auto [scene, look] = page.board();
    const auto hit = [&] { return scene->at({600000, 0}, 1000, look->frontToBack()); };
    page.showOnly(ui::FootprintPage::Mask);
    ASSERT_EQ(hit().size(), 1);
    EXPECT_EQ(scene->shape(hit().front()).id, page.pads[0]);
    page.showOnly(ui::FootprintPage::Copper);
    EXPECT_TRUE(hit().empty());
    page.showOnly(ui::FootprintPage::Paste);
    EXPECT_TRUE(scene->at({0, 0}, 1000, look->frontToBack()).empty());
    int moves = 0;
    page.move = [&](QList<int> pads, QList<int> prints, Point by) {
        EXPECT_EQ(pads, QList<int>{1});
        EXPECT_TRUE(prints.isEmpty());
        EXPECT_EQ(by, (Point{300000, -100000}));
        ++moves;
    };
    page.previewMove({page.pads[1]}, {}, {.31, -.09});
    page.finishMove({page.pads[1]}, {}, false);
    EXPECT_EQ(moves, 0);
    page.previewMove({page.pads[1]}, {}, {.31, -.09});
    page.finishMove({page.pads[1]}, {}, true);
    EXPECT_EQ(moves, 1);
}

TEST(BoardFootprintEdit, GridAndCircle) {
    EXPECT_TRUE(bench::gridFits(bench::footprintGrid()));
    FootprintEdit edit("Test");
    Pad first{.shape = PadShape::Rectangle, .at = {2000000, 0}, .size = {1000000, 600000}};
    edit.pattern(first, {.columns = 4, .centre = Point{}, .prefix = "B", .start = 10, .step = -2});
    EXPECT_EQ(edit.pad(1).at, (Point{0, 2000000}));
    EXPECT_EQ(edit.pad(3).number, "B4");
    edit.number({3, 2, 1, 0}, "P", 3, 2);
    EXPECT_EQ(edit.pad(0).number, "P9");
    edit.dimension(0, 2, 5);
    EXPECT_DOUBLE_EQ(edit.measure(0, 2), 5);
    EXPECT_TRUE(edit.undo());
    EXPECT_DOUBLE_EQ(edit.measure(0, 2), 4);
    const auto before = edit.work();
    EXPECT_THROW(edit.number({0, 8}, "", 1, 1), std::runtime_error);
    EXPECT_THROW(edit.pattern(first, {.columns = 5001}), std::runtime_error);
    EXPECT_EQ(edit.work(), before);
}

TEST(BoardFootprintEdit, OpeningsFollowTheActualPolygon) {
    Pad p{.shape = PadShape::Polygon,
          .angle = 90,
          .outline = {{0, 0}, {2000000, 0}, {2000000, 1000000}, {0, 1000000}}};
    p.mask = 100000;
    p.paste = -100000;
    EXPECT_NEAR(padOpening(p, LayerKind::Mask).area() / 1e12, 2 + .6 + .01 * std::numbers::pi, .001);
    EXPECT_NEAR(padOpening(p, LayerKind::Paste).area() / 1e12, 1.8 * .8, 1e-6);
    p.hasMask = false;
    EXPECT_TRUE(padOpening(p, LayerKind::Mask).empty());
}

TEST(BoardFootprintEdit, DimensionsDriveUntilTheFirstEdit) {
    FootprintEdit edit("Chip");
    Package chip;
    chip.name = "Chip";
    chip.span = 1.6;
    chip.foot = .3;
    chip.leadWidth = .8;
    chip.height = .5;
    edit.generate(chip);
    EXPECT_FALSE(edit.work().detached);
    edit.copy({1}, {0, 2000000}, true, false);
    EXPECT_EQ(edit.pad(2).at.x, -edit.pad(1).at.x);
    EXPECT_TRUE(edit.work().detached);
    ASSERT_TRUE(edit.undo());
    EXPECT_FALSE(edit.work().detached);
    EXPECT_TRUE(edit.problems().empty());
    edit.change([](Footprint& f) { f.body.offset[0] = 10; });
    EXPECT_TRUE(edit.problems().join(" ").contains("3D body"));
}

TEST(BoardFootprintEdit, AnotherNameKeepsTheDimensions) {
    FootprintEdit edit("Chip");
    Package chip;
    chip.name = "Chip";
    chip.span = 1.6;
    chip.foot = .3;
    chip.leadWidth = .8;
    chip.height = .5;
    edit.generate(chip);
    edit.change([](Footprint& f) { f.name = "0603"; });
    EXPECT_FALSE(edit.work().detached);
    EXPECT_EQ(edit.work().package->name, "0603");
    edit.move({0}, {}, {100000, 0});
    EXPECT_TRUE(edit.work().detached);
}

TEST(BoardFootprintEdit, TheMarkAndPinOneAreOne) {
    FootprintEdit edit("Mark");
    edit.markPinOne({1000000, 0}, false, 300000);
    edit.markPinOne({2000000, 0}, false, 300000);
    ASSERT_EQ(edit.drawing().prints.size(), 1);
    edit.move({}, {0}, {0, 500000});
    EXPECT_EQ(edit.drawing().pinOne, (Point{2000000, 500000}));
    EXPECT_EQ(std::get<PrintLine>(edit.drawing().prints[0].shape).to, (Point{2000000, 500000}));
    edit.remove({}, {0});
    EXPECT_FALSE(edit.drawing().pinOne);
    EXPECT_TRUE(edit.undo());
    EXPECT_TRUE(edit.drawing().pinOne);
}

// A transistor's pins are B, C and E, its pads 1 to 3; and the symbol is the design's own.
TEST(BoardFootprintEdit, PinsAreFoundOnPadsWithOtherNumbers) {
    electrical::Symbol own;
    own.name = "own";
    own.units.append(electrical::SymbolUnit{});
    for (const char* number : {"B", "C", "E"})
        own.units[0].pins.append(electrical::Pin{.number = number});
    auto symbols = std::make_shared<electrical::SymbolSet>();
    symbols->add(own);
    FootprintEdit edit("SOT-23");
    edit.use(symbols);
    edit.pattern({.shape = PadShape::Circle, .size = {500000, 500000}}, {.columns = 3, .pitch = {1000000, 0}});
    auto work = edit.work();
    work.symbol = "own";
    edit.set(work);
    EXPECT_TRUE(edit.problems().join(" ").contains("B, C, E"));
    work.pins = {{"B", {"1"}}, {"C", {"3"}}, {"E", {"2"}}};
    edit.set(work);
    EXPECT_FALSE(edit.problems().join(" ").contains("Pins without pads")) << edit.problems().join("; ").toStdString();
    QTemporaryDir folder;
    edit.save(folder.filePath("own.json"));
    FootprintEdit again("Again");
    again.open(folder.filePath("own.json"));
    EXPECT_EQ(again.work(), edit.work());
}

TEST(BoardFootprintEdit, APartialSweepIncludesBothEndsAndACopyReflectsLocalPoints) {
    FootprintEdit edit("Ends");
    Pad p{.shape = PadShape::Polygon,
          .at = {2000000, 0},
          .angle = 30,
          .outline = {{0, 0}, {1000000, 0}, {0, 500000}}};
    edit.pattern(p, {.columns = 3, .centre = Point{}, .sweep = -180});
    EXPECT_EQ(edit.pad(1).at, (Point{0, -2000000}));
    EXPECT_EQ(edit.pad(2).at, (Point{-2000000, 0}));
    edit.copy({0}, {0, 3000000}, true, false);
    EXPECT_EQ(edit.pad(3).angle, -30);
    EXPECT_EQ(edit.pad(3).at, (Point{-2000000, 3000000}));
    EXPECT_EQ(edit.pad(3).outline[1], (Point{-1000000, 0}));
    const auto before = edit.work();
    EXPECT_THROW(edit.copy({0}, {510000000, 0}, false, false), std::runtime_error);
    EXPECT_EQ(edit.work(), before);
}

} // namespace
