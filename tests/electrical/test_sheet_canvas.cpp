#include "bench/CanvasFixture.h"

#include <gtest/gtest.h>

namespace bl::ui {

TEST(ElectricalCanvas, PickingRectangleGridAndCancelledDrag) {
    bench::CanvasFixture owner;
    CanvasPage page(owner);
    page.reload();
    const auto id = owner.display.items[owner.middle].owner;
    const auto pressed = page.hit({151, 76}, 0.5);
    EXPECT_EQ(pressed.annotation, id);
    EXPECT_FALSE(pressed.snap);
    EXPECT_TRUE(page.hit({151, 77}, 0.5).empty());
    page.select(page.inRectangle({149.9, 75.9, 152.1, 76.1}));
    EXPECT_EQ(page.selected(), QList<QUuid>{id});
    EXPECT_TRUE(page.inRectangle({150.1, 75.9, 152.1, 76.1}).empty());
    page.grid(2);
    const auto grid = page.hit({4.8, -3.5}, 0.5);
    ASSERT_TRUE(grid.snap);
    EXPECT_EQ(grid.snap->x, 4);
    EXPECT_EQ(grid.snap->y, -4);
    page.preview(pressed, {156.2, 79.8});
    EXPECT_EQ(owner.delta.x, 4);
    EXPECT_EQ(owner.delta.y, 4);
    page.finish(false);
    EXPECT_EQ(owner.cancelled, 1);
    EXPECT_EQ(owner.delta.x, 0);
    page.preview(pressed, {155, 76});
    page.switchPage(1);
    EXPECT_EQ(owner.cancelled, 2);
    EXPECT_TRUE(page.selected().empty());
    EXPECT_TRUE(page.hit(pressed.at, 0.5).empty());
    page.switchPage(0);
    EXPECT_EQ(page.hit(pressed.at, 0.5).annotation, id);
}

TEST(ElectricalCanvas, SelectionKeepsWhatShowsNothing) {
    struct Quiet : bench::CanvasFixture {
        QList<QUuid> ids{QUuid::createUuid()};
        ui::SheetPage page() const override {
            auto page = CanvasFixture::page();
            page.ids = ids;
            return page;
        }
    } owner;
    CanvasPage page(owner);
    page.reload();
    page.select({owner.ids.front(), QUuid::createUuid()}); // the second is gone
    page.reload();
    EXPECT_EQ(page.selected(), owner.ids);
    const auto row = page.inRectangle({-1, 0, 301, 2}); // in the order they are drawn
    ASSERT_EQ(row.size(), 100);
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(row[i], owner.display.items[i].owner);
    }
}

TEST(ElectricalCanvas, PartialPaintMatchesFullPaintIncludingOverlaps) {
    bench::CanvasFixture owner;
    CanvasPage page(owner);
    page.reload();
    auto image = owner.full(page);
    const auto before = image.copy();
    const auto touched = owner.repair(page, image);
    EXPECT_GT(touched, 0u);
    EXPECT_LT(touched, 100u);
    EXPECT_NE(image, before);
    EXPECT_EQ(image, owner.full(page));
    EXPECT_TRUE(page.hit({151, 76}, 0.5).empty());
    EXPECT_EQ(page.hit({150.5, 78.5}, 0.25).annotation, owner.display.items[owner.middle].owner);
    auto change = owner.moved();
    change.item.owner = QUuid::createUuid();
    EXPECT_FALSE(page.replace(std::span(&change, 1)));
}

// A board under the page: its shapes are found and selected like items, and the items on top of it come first.
TEST(ElectricalCanvas, ABoardUnderThePage) {
    struct Under : bench::CanvasFixture {
        board::Scene scene;
        board::Look look;
        BoardUnder board() override { return {&scene, &look}; }
    } owner;
    const auto mm = [](double x, double y) { return planar::Point{planar::fromMm(x), planar::fromMm(y)}; };
    const QUuid track = QUuid::createUuid(), pad = QUuid::createUuid(), net = QUuid::createUuid();
    owner.look.layers = {{1, Qt::red}, {2, Qt::blue}};
    owner.scene.add({track, net, 1, board::Stroke{mm(-30, -10), mm(-20, -10), planar::fromMm(1)}});
    owner.scene.add({track, net, 1, board::Stroke{mm(-20, -10), mm(-20, -20), planar::fromMm(1)}});
    owner.scene.add({pad, net, 2, board::Rounded{mm(-20, -10), mm(4, 4)}});
    CanvasPage page(owner);
    page.reload();
    EXPECT_EQ(page.hit({-21.5, -10}, 0.1).annotation, track); // before the pad on the other side
    owner.look.fromBelow = true;
    EXPECT_TRUE(page.mirrored());
    EXPECT_EQ(page.hit({-21.5, -10}, 0.1).annotation, pad);
    EXPECT_EQ(page.hit({-25, -10}, 0.1).annotation, track);
    EXPECT_TRUE(page.hit({-25, -12}, 0.1).empty());
    EXPECT_EQ(page.hit({-25, -12}, 1.6).annotation, track); // near enough
    const auto extent = page.extent();
    EXPECT_NEAR(extent.x0, -30.5, 1e-9);
    EXPECT_NEAR(extent.y1, -8, 1e-9);

    EXPECT_EQ(page.inRectangle({-31, -13, -17, -7}), QList<QUuid>{pad}); // the track goes on below it
    const auto all = page.inRectangle({-31, -21, -17, -7});
    EXPECT_EQ(QSet<QUuid>(all.begin(), all.end()), (QSet<QUuid>{pad, track}));
    page.select({pad, QUuid::createUuid()});
    EXPECT_EQ(owner.scene.marksOf(owner.scene.of(pad).front()), board::Selected);
    EXPECT_EQ(owner.scene.marksOf(owner.scene.of(track).front()), 0);
    page.point(track);
    EXPECT_EQ(owner.scene.marksOf(owner.scene.of(track).back()), board::Pointed);
    page.reload();
    EXPECT_EQ(page.selected(), QList<QUuid>{pad}); // the one that is not there is dropped
    owner.scene.remove(owner.scene.of(pad).front());
    page.reload();
    EXPECT_TRUE(page.selected().empty());

    // The items of the page lie on top: an airwire, a dimension.
    const auto found = page.hit({151, 76}, 0.5).annotation;
    EXPECT_EQ(found, owner.display.items[owner.middle].owner);
    owner.scene.add({track, net, 1, board::Stroke{mm(151, 70), mm(151, 80), planar::fromMm(3)}});
    EXPECT_EQ(page.hit({151, 76}, 0.5).annotation, found);
    EXPECT_EQ(page.hit({152.2, 74}, 0.1).annotation, track);
}

TEST(ElectricalCanvas, DimensionsReadFromBelow) {
    using namespace drawing;
    const auto image = [](bool below, double angle, TextAlign align, double x) {
        QImage result(400, 200, QImage::Format_ARGB32_Premultiplied);
        result.fill(Qt::white);
        QPainter painter(&result);
        painter.translate(200, 110);
        painter.scale(below ? -8 : 8, -8);
        const Label label{.at = {x, 0}, .text = "12.5", .angle = angle, .align = align};
        const std::vector<Item> items{{.layer = Layer::Dimension, .shape = label}};
        paint(painter, items);
        painter.end();
        return result;
    };
    const auto upright = image(false, 0, TextAlign::Centre, -5);
    EXPECT_NE(upright, image(false, 0, TextAlign::Centre, 5));
    EXPECT_EQ(upright, image(true, 0, TextAlign::Centre, 5));
    EXPECT_EQ(image(false, -0.3, TextAlign::Right, -5), image(true, 0.3, TextAlign::Left, 5));
}

} // namespace bl::ui
