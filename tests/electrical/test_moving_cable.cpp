#include "bench/MotionCableFixture.h"
#include "route/Bow.h"

#include <QElapsedTimer>
#include <gtest/gtest.h>
#include <numbers>

namespace bl::assembly {
namespace {

TEST(RouteMotion, TenCablesOverFiveHundredSteps) {
    const auto model = bench::wiredLid(10);
    const auto recording = bench::slideCables(model, 500);
    EXPECT_TRUE(bench::checkedCables(checkCables(model, recording)));
}

TEST(RouteMotion, RestoreTenCables) {
    auto model = bench::wiredLid(10);
    const auto recording = bench::slideCables(model, 10);
    QElapsedTimer timer;
    timer.start();
    for (int i = 1; i <= 10; ++i) {
        ASSERT_TRUE(restoreFrame(model, recording, i));
        const auto& p = *model.components.back().part;
        ASSERT_EQ(p.bodies.size(), 10u);
        for (const auto& path : p.features.front().routed->paths)
            EXPECT_NEAR(path->length, 100 - 2 * i, 1e-5);
    }
    RecordProperty("restore_ms", int(timer.elapsed()));
    model = bench::wiredLid(10);
    auto fresh = bench::slideCables(model, 10);
    timer.restart();
    for (int i = 1; i <= 10; ++i) {
        auto shown = model;
        ASSERT_TRUE(showMovingCables(shown, fresh, i));
        EXPECT_TRUE(shown.components.back().part->bodies.empty());
        double length = 0;
        for (const auto& line : shown.explodeLines)
            length += line.from.Distance(line.to);
        EXPECT_NEAR(length, 1020., 1.);
    }
    RecordProperty("preview_ms", int(timer.elapsed()));
    EXPECT_EQ(model.components.back().part->bodies.size(), 10u);
}

// A guide 80 mm from the shoulder and a moving terminal turned towards it.
// One 60 mm link, or links of 40 and 20 mm driven by two equal motor angles.
MovingCable sweep(bool two, int steps) {
    const auto model = bench::wiredLid(1);
    auto motion = bench::slideCables(model, steps);
    for (auto& frame : motion.frames) {
        const auto t = (frame.time - .5) * std::numbers::pi;
        const double x = 80 + (two ? 40 : 60) * std::cos(t) + (two ? 20 * std::cos(2 * t) : 0);
        const double y = (two ? 40 : 60) * std::sin(t) + (two ? 20 * std::sin(2 * t) : 0);
        auto& pose = frame.poses.front();
        pose.position = {x, y, 0};
        pose.rotation = gp_Quaternion(gp_Vec(0, 0, 1), std::atan2(y, x));
    }
    const auto cables = checkCables(model, motion);
    EXPECT_EQ(cables.size(), 1u);
    const auto& c = cables.at(0);
    EXPECT_NEAR(c.available, 102., 1e-6);
    EXPECT_TRUE(c.flexes);
    EXPECT_GT(c.samples.front().slack, 0);
    EXPECT_GT(c.samples.back().slack, 0);
    EXPECT_NEAR(c.samples[c.shortest].slack, -38., 1e-5);
    EXPECT_NEAR(c.samples[c.shortest].at.X(), 140., 1e-5);
    EXPECT_EQ(c.shortest, steps / 2);
    auto display = model;
    EXPECT_TRUE(showMovingCables(display, motion, c.shortest));
    double shown = 0;
    for (const auto& line : display.explodeLines)
        shown += line.from.Distance(line.to);
    EXPECT_NEAR(shown, c.available, 1e-5);
    // From the cosine rule, the square of the span is 10000 + 9600 cos(t)
    // or 5200 + 8000 cos(t) + 6400 cos(t)^2 for the articulated arm.
    const auto rhs = 102 * 102;
    const double cosine =
        two ? (std::sqrt(8000. * 8000 + 4. * 6400 * (rhs - 5200)) - 8000) / 12800 : (rhs - 10000) / 9600.;
    const double crossing = .5 - std::acos(cosine) / std::numbers::pi;
    const auto shortAt = std::ranges::find_if(c.samples, [](auto s) { return s.slack < 0; });
    EXPECT_NE(shortAt, c.samples.end());
    if (shortAt != c.samples.end())
        EXPECT_NEAR(shortAt->time, crossing, 1. / steps);
    return c;
}

TEST(RouteMotion, ShortInTheMiddleOfOneOrTwoTurns) {
    for (const bool two : {false, true}) {
        const auto coarse = sweep(two, 40);
        const auto fine = sweep(two, 160);
        EXPECT_NEAR(coarse.samples[coarse.shortest].slack, fine.samples[fine.shortest].slack, 1e-5);
        EXPECT_NEAR(coarse.samples[coarse.tightest].radius, fine.samples[fine.tightest].radius, .01);
    }
}

TEST(RouteMotion, KnownBendAndAllowances) {
    auto part = std::make_shared<doc::PartModel>();
    auto& f = part->features.emplace_back();
    f.type = doc::FeatureType::Route;
    auto graph = std::make_shared<doc::RouteGraph>();
    auto& wire = graph->wires.emplace_back();
    wire.diameter = 1;
    wire.movingBend = 16;
    wire.fixedBend = 4;
    wire.cut.start = 3;
    wire.cut.end = 7;
    wire.cut.slack = 0;
    wire.cut.step = 1e-7;
    auto& segment = graph->segments.emplace_back();
    segment.smooth = false;
    segment.radius = 12;
    segment.wires.push_back(wire.id);
    for (const auto& at : {gp_Pnt(0, 0, 0), gp_Pnt(50, 0, 0), gp_Pnt(50, 50, 0)}) {
        auto& node = graph->nodes.emplace_back();
        node.at = at;
        segment.nodes.push_back(node.id);
    }
    f.route = graph;
    doc::rebuild(*part);
    AssemblyModel model;
    model.components.emplace_back().part = part;
    auto recording = bench::slideCables(model, 2);
    const auto cables = checkCables(model, recording);
    ASSERT_EQ(cables.size(), 1u);
    const auto& cable = cables.front();
    EXPECT_NEAR(cable.available, 76 + 6 * std::numbers::pi, 1e-6);
    // Nothing of it moves, so it is held to the limit of a fixed cable, unless it was set to be a moving one.
    EXPECT_FALSE(cable.flexes);
    EXPECT_DOUBLE_EQ(cable.limit, 4.);
    for (const auto& s : cable.samples) {
        EXPECT_NEAR(s.slack, 0., 1e-6);
        EXPECT_NEAR(s.radius, 12., 1e-6);
        EXPECT_FALSE(cable.isTight(s));
    }
    auto moving = std::make_shared<doc::RouteGraph>(*graph);
    moving->wires.front().cut.moving = true;
    f.route = moving;
    doc::rebuild(*part);
    const auto set = checkCables(model, recording);
    ASSERT_EQ(set.size(), 1u);
    EXPECT_DOUBLE_EQ(set.front().limit, 16.);
    EXPECT_NEAR(set.front().samples.front().radius, 16., 1e-6) << "its corners are built that wide";
}

// A cable held at both ends at the same height takes the shape h/2 (1 - cos(2 pi x / L)) while it sags little. With
// 1 mm too much over 100 mm it hangs down by 2/pi sqrt(L), and bends by L^2 / (2 pi^2 h) where it is held.
TEST(RouteMotion, WhatIsTooMuchHangsDown) {
    using route::Vector;
    const std::vector<route::Guide> ends{{{0, 0, 0}, Vector(1, 0, 0)}, {{100, 0, 0}, Vector(-1, 0, 0)}};
    const auto path = route::fit(ends, route::Style::Smooth, 5);
    ASSERT_NEAR(path.length, 100., 1e-6);
    const auto hanging = route::bowed(path, 101, {0, -1, 0});
    EXPECT_NEAR(hanging.length, 101., 1e-3);
    const double sag = 2 / std::numbers::pi * 10;
    EXPECT_NEAR(hanging.at(50.5).point.y(), -sag, .03 * sag);
    const double radius = 10000 / (2 * std::numbers::pi * std::numbers::pi * sag);
    EXPECT_NEAR(hanging.tightest.radius, radius, .04 * radius);
    EXPECT_NEAR(hanging.at(0).tangent.x(), 1., 1e-9);
    EXPECT_NEAR(hanging.at(101).tangent.x(), 1., 1e-9);
    // One that hangs upright has no side that is lower.
    const std::vector<route::Guide> upright{{{0, 0, 0}, Vector(0, -1, 0)}, {{0, -100, 0}, Vector(0, 1, 0)}};
    EXPECT_NEAR(route::bowed(route::fit(upright, route::Style::Smooth, 5), 103, {0, -1, 0}).length, 103., 1e-3);
}

} // namespace
} // namespace bl::assembly
