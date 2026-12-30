#include "assembly/AssemblyDocument.h"
#include "bench/RouteFixture.h"
#include "doc/PartFile.h"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::electrical {
namespace {
RoutePick point(double x, double y = 0) {
    RoutePick p;
    p.node.at = {x, y, 0};
    return p;
}

TEST(RouteDraft, TwoPointsAndAnotherEdit) {
    RouteDraft d;
    d.choose("UL 1007 24 AWG");
    EXPECT_THROW(d.choose("Unknown"), std::invalid_argument);
    d.colour("GNYE");
    EXPECT_TRUE(d.wires.front().stripe);
    d.insert(0, point(0));
    EXPECT_FALSE(d.problem().isEmpty());
    d.insert(1, point(100));
    EXPECT_TRUE(d.problem().isEmpty());
    EXPECT_NEAR(d.preview().length, 100., 1e-8);
    doc::PartModel m;
    auto id = d.apply(m);
    doc::rebuild(m);
    ASSERT_TRUE(m.feature(id)->routed);
    RouteDraft edit;
    edit.open(m, *m.feature(id));
    EXPECT_EQ(edit.points.front().node.id, d.points.front().node.id);
    EXPECT_EQ(edit.run.id, d.run.id);
    EXPECT_TRUE(edit.wires.front().stripe);
    edit.split(0, {50, 0, 0});
    EXPECT_TRUE(edit.drag(1, {50, 18, 0}));
    edit.run.smooth = false;
    edit.run.radius = 8;
    EXPECT_EQ(edit.apply(m), id);
    doc::rebuild(m);
    ASSERT_TRUE(m.feature(id)->routed);
    EXPECT_EQ(m.features.size(), 1u);
    EXPECT_GT(edit.preview().length, 100);
    EXPECT_NEAR(edit.preview().length, m.feature(id)->routed->paths.first()->length, 1e-7);
    edit.insert(1, point(80));
    edit.reorder(1, 2);
    EXPECT_EQ(edit.points[1].node.at.Y(), 18);
    edit.remove(2);
    EXPECT_EQ(edit.points.size(), 3u);
}

TEST(RouteDraft, HoldOnTrimmedFaceAndFlagBends) {
    RouteDraft d;
    d.choose("UL 1007 24 AWG");
    d.points = {point(0), point(20), point(40)};
    d.points[1].face = BRepBuilderAPI_MakeFace(gp_Pln(gp::XOY()), 0, 50, -20, 20).Face();
    ASSERT_TRUE(d.drag(1, {20, 30, 10}));
    EXPECT_NEAR(d.points[1].node.at.Y(), 20, 1e-8);
    EXPECT_NEAR(d.points[1].node.at.Z(), 0, 1e-8);
    d.run.radius = 100;
    d.run.smooth = false;
    EXPECT_FALSE(d.preview().tight.empty());
    d.run.radius = 4;
    EXPECT_TRUE(d.preview().tight.empty());
}

TEST(RouteDraft, PinsAndClipsCannotBeDragged) {
    auto m = bench::leads(1);
    auto picks = routeTargets(&m, nullptr);
    ASSERT_EQ(picks.size(), 7u);
    RouteDraft d;
    d.choose("UL 1007 24 AWG");
    d.points = {picks[0], picks[1]};
    EXPECT_FALSE(d.problem().isEmpty());
    EXPECT_FALSE(d.drag(0, {1, 2, 3}));
    EXPECT_FALSE(d.drag(1, {1, 2, 3}));
    d.insert(2, picks.back());
    EXPECT_TRUE(d.problem().isEmpty());
    EXPECT_NEAR(d.preview().length, 300, 1e-7);
    d.reorder(0, 1);
    EXPECT_FALSE(d.problem().isEmpty());
}

TEST(RouteDraft, NewHarnessFollowsItsConnector) {
    QTemporaryDir dir;
    auto m = bench::leads(1);
    const auto connector = dir.filePath("pins.blpart");
    ASSERT_TRUE(doc::savePart(m, connector));
    assembly::PartCache cache;
    assembly::AssemblyModel a;
    auto& c = a.components.emplace_back();
    c.file = connector;
    c.fileId = m.fileId;
    c.name = "Plug";
    c.fixed = true;
    c.placement.position.SetX(10);
    assembly::AssemblyDocument doc("Frame", a, cache);
    auto targets = routeTargets(nullptr, &doc.model());
    ASSERT_EQ(targets.size(), 7u);
    EXPECT_NEAR(targets.front().node.at.X(), 10, 1e-7);
    RouteDraft d;
    d.choose("UL 1007 24 AWG");
    d.points = {targets.front(), point(110)};
    const auto path = dir.filePath("loom.blpart");
    EXPECT_TRUE(saveHarness(doc, d, path).isEmpty());
    ASSERT_EQ(doc.model().components.size(), 2u);
    auto length = [&]() {
        const auto& part = *doc.model().components.back().part;
        return part.features.front().routed->paths.first()->length;
    };
    EXPECT_NEAR(length(), 100, 1e-6);
    doc.transact("Move", [](auto& next) {
        next.components.front().placement.position.SetX(20);
        return true;
    });
    EXPECT_NEAR(length(), 90, 1e-6);
    doc.undo();
    EXPECT_NEAR(length(), 100, 1e-6);
    EXPECT_FALSE(saveHarness(doc, d, path).isEmpty());
    doc.undo();
    EXPECT_EQ(doc.model().components.size(), 1u);
}

TEST(RouteDraft, KeepsCutsAndBendsAsAMovingCable) {
    RouteDraft d;
    d.choose("UL 1007 24 AWG", 2);
    d.wires[1].cut.end = 12;
    d.choose("YSLY-OZ 2 x 0.5 mm²", 3);
    EXPECT_EQ(d.wires[1].cut.end, 12);
    EXPECT_FALSE(d.wires[2].cut.end);
    const auto still = d.radius();
    auto moving = std::make_shared<doc::RouteDefaults>();
    moving->harness.moving = true;
    d.defaults = moving;
    d.measureBundle();
    EXPECT_GT(d.radius(), still);
    EXPECT_NEAR(d.radius(), d.wires.front().movingBend, 1e-9);
}

TEST(RouteDraft, ThirtyPreviews) {
    auto d = bench::cableDraft();
    EXPECT_TRUE(bench::moveCablePoint(d));
}
} // namespace
} // namespace bl::electrical
