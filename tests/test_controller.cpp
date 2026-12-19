#include "core/Settings.h"
#include "core/SixAxis.h"
#include "render/ControllerMotion.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

namespace bl::sixaxis {
namespace {

TEST(Controller, Reports) {
    const std::uint8_t combined[]{1, 0x5e, 1, 0xa2, 0xfe, 0, 0, 175, 0, 0, 0, 0x51, 0xff};
    const std::uint8_t first[]{1, 0x5e, 1, 0xa2, 0xfe, 0, 0};
    const std::uint8_t second[]{2, 175, 0, 0, 0, 0x51, 0xff};
    const std::uint8_t push[]{3, 0x81, 2, 0, 0x80};
    const std::uint8_t release[]{3, 0};
    State state, split;
    EXPECT_TRUE(state.report(combined));
    EXPECT_EQ(state.axes, (Axes{1, -1, 0, .5, 0, -.5}));
    EXPECT_TRUE(split.report(second));
    EXPECT_TRUE(split.report(first));
    EXPECT_TRUE(split.report(push));
    EXPECT_EQ(split.axes, state.axes);
    EXPECT_EQ(split.buttons, 0x80000281u);
    EXPECT_TRUE(split.report(release));
    EXPECT_EQ(split.buttons, 0u);
    EXPECT_FALSE(split.report(std::span(first).first(6)));
    EXPECT_FALSE(split.report({}));
    EXPECT_EQ(split.axes, state.axes);
}

TEST(Controller, QuietWithoutInput) {
    State state;
    EXPECT_EQ(state.buttons, 0u);
    EXPECT_EQ(motion(state.axes, {}, .016), Motion{});
    EXPECT_EQ(motion({.05, -.05, 0, .01, -.04, .04}, {}, .016), Motion{});
}

TEST(Controller, EveryAxis) {
    Options o;
    o.sensitivity = 2;
    o.deadZone = .2;
    o.gain = {1, .5, .25, 2, 3, 4};
    const Axes full{1, 1, 1, 1, 1, 1};
    const auto step = motion(full, o, .5);
    EXPECT_DOUBLE_EQ(step.x, 1);
    EXPECT_DOUBLE_EQ(step.y, .5);
    EXPECT_DOUBLE_EQ(step.zoom, .5);
    EXPECT_DOUBLE_EQ(step.pitch, std::numbers::pi);
    EXPECT_DOUBLE_EQ(step.yaw, 1.5 * std::numbers::pi);
    EXPECT_DOUBLE_EQ(step.roll, 2 * std::numbers::pi);
    o.invert.fill(true);
    EXPECT_EQ(motion(full, o, .5), (Motion{-1, -.5, -.5, -step.pitch, -step.yaw, -step.roll}));
    o.dominant = true;
    EXPECT_EQ(motion(full, o, .5), (Motion{0, 0, 0, 0, 0, -step.roll}));
    EXPECT_EQ(motion(full, o, .5, true), (Motion{-1}));
    o.lockRotation = true;
    EXPECT_EQ(motion(full, o, .5), (Motion{-1}));
    o.lockTranslation = true;
    EXPECT_EQ(motion(full, o, .5), Motion{});
    o.lockRotation = false;
    EXPECT_EQ(motion(full, o, .5), (Motion{0, 0, 0, 0, 0, -step.roll}));
    o.lockTranslation = false;
    EXPECT_NEAR(motion({.6}, o, .5).x, -.5, 1e-12);
}

TEST(Controller, CameraPivotAndTiming) {
    const gp_Pnt pivot(2, 1, 0);
    const auto move = [&](int frames, Axes axes) {
        Handle(Graphic3d_Camera) camera = new Graphic3d_Camera;
        camera->SetEyeAndCenter(gp_Pnt(0, 0, 50), gp::Origin());
        camera->SetUp(gp::DY());
        camera->SetScale(100);
        for (int i = 0; i < frames; ++i) {
            render::moveCamera(*camera, pivot, motion(axes, {}, 1. / frames));
        }
        return camera;
    };
    for (auto axes : {Axes{1, 1}, Axes{0, 0, 1}, Axes{0, 0, 0, .5, 1, .4}}) {
        auto a = move(30, axes), b = move(144, axes);
        EXPECT_NEAR(a->Eye().Distance(b->Eye()), 0, 1e-8);
        EXPECT_NEAR(a->Up().Angle(b->Up()), 0, 1e-8);
        EXPECT_NEAR(a->Scale(), b->Scale(), 1e-8);
    }
    EXPECT_NEAR(move(60, {0, 0, 1})->Scale(), 100 * std::exp(-2.), 1e-8);
    EXPECT_NEAR(move(60, {0, 0, 0, 1})->Center().Distance(pivot), gp::Origin().Distance(pivot), 1e-8);
    EXPECT_LT(move(60, {1})->Center().X(), 0);
}

TEST(Controller, Restart) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto file = dir.filePath("controller.json").toStdWString();
    Settings s;
    s.load(file);
    Options o;
    o.gain[2] = .6;
    o.invert[5] = true;
    o.deadZone = .3;
    o.sensitivity = 3;
    o.dominant = true;
    o.lockTranslation = true;
    o.lockRotation = true;
    o.buttons[31] = "view.top";
    o.write(s);
    ASSERT_TRUE(s.save());
    Settings restarted;
    restarted.load(file);
    EXPECT_EQ(Options::read(restarted), o);
    EXPECT_FALSE(isCommand("file.close"));
}

} // namespace
} // namespace bl::sixaxis
