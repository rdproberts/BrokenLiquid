// Modelled threads (PLAN.md 12.1).

#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "kernel/Threads.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl::kernel;

namespace {

constexpr double kPi = std::numbers::pi;

// The volume a thread's teeth add over `length`, by Pappus: the tooth's area turned about the axis
// at the radius of its centroid, a pitch's worth of tooth for every pitch of length.
double toothVolume(const ThreadForm& f, double minor, double length) {
    const double depth = threadDepth(f), a = f.pitch * (1 - f.root), b = f.pitch * f.crest;
    const double area = (a + b) / 2 * depth;
    const double centroid = minor + depth * (a + 2 * b) / (3 * (a + b));
    return area * 2 * kPi * centroid * length / f.pitch;
}

} // namespace

TEST(Threads, IsoDepth) {
    ThreadForm m6;
    EXPECT_NEAR(threadDepth(m6), 5.0 / 8.0 * std::sqrt(3.0) / 2.0, 1e-12); // 5H/8
}

TEST(Threads, OnAShaft) {
    for (const bool left : {false, true}) {
        ThreadCut t;
        t.length = 10;
        t.leftHand = left;
        const gp_Ax3 start(gp_Pnt(0, 0, 20), gp_Dir(0, 0, -1), gp_Dir(1, 0, 0)); // down from the end of the shaft
        std::string error;
        const TopoDS_Shape groove = threadGroove(start, 3.0, t, error);
        ASSERT_FALSE(groove.IsNull()) << error;
        const TopoDS_Shape shaft = BRepPrimAPI_MakeCylinder(3.0, 20.0).Shape();
        BRepAlgoAPI_Cut cut(shaft, groove);
        ASSERT_TRUE(cut.IsDone());
        const auto stats = computeStats(cut.Shape());
        EXPECT_TRUE(stats.valid);
        EXPECT_EQ(stats.solids, 1);
        const double minor = 3.0 - threadDepth(t.form);
        const double expected = kPi * 9 * 10 + kPi * minor * minor * 10 + toothVolume(t.form, minor, 10);
        EXPECT_NEAR(stats.volume, expected, 0.01 * expected);
        EXPECT_NEAR(stats.bbox[5], 20, 1e-6);
    }
}

TEST(Threads, OnAWiderShaftWithClearance) {
    ThreadCut t;
    t.length = 6;
    t.clearance = 0.2;
    const gp_Ax3 start(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    std::string error;
    const TopoDS_Shape groove = threadGroove(start, 4.0, t, error);
    ASSERT_FALSE(groove.IsNull()) << error;
    BRepAlgoAPI_Cut cut(BRepPrimAPI_MakeCylinder(4.0, 15.0).Shape(), groove);
    const auto stats = computeStats(cut.Shape());
    EXPECT_TRUE(stats.valid);
    EXPECT_EQ(stats.solids, 1);
    const double minor = 3.0 - threadDepth(t.form) - 0.2;
    const double expected = kPi * 16 * 9 + kPi * minor * minor * 6 + toothVolume(t.form, minor, 6);
    EXPECT_NEAR(stats.volume, expected, 0.01 * expected);
}

TEST(Threads, InAHole) {
    ThreadCut t;
    t.length = 8;
    t.internal = true;
    const TopoDS_Shape block = BRepAlgoAPI_Cut(BRepPrimAPI_MakeBox(gp_Pnt(-6, -6, 0), 12, 12, 10).Shape(),
                                               BRepPrimAPI_MakeCylinder(2.5, 10).Shape())
                                   .Shape();
    std::string error;
    const gp_Ax3 start(gp_Pnt(0, 0, 10), gp_Dir(0, 0, -1), gp_Dir(1, 0, 0));
    const TopoDS_Shape groove = threadGroove(start, 2.5, t, error);
    ASSERT_FALSE(groove.IsNull()) << error;
    BRepAlgoAPI_Cut cut(block, groove);
    ASSERT_TRUE(cut.IsDone());
    const auto stats = computeStats(cut.Shape());
    EXPECT_TRUE(stats.valid);
    EXPECT_EQ(stats.solids, 1);
    const double before = computeStats(block).volume;
    EXPECT_LT(stats.volume, before - 0.5 * toothVolume(t.form, 2.5, 8));
    EXPECT_GT(stats.volume, before - 1.5 * toothVolume(t.form, 2.5, 8));
    // Too small a hole, too much clearance, no length.
    EXPECT_TRUE(threadGroove(start, 1.5, t, error).IsNull());
    EXPECT_NE(error.find("hole is smaller"), std::string::npos) << error;
    t.clearance = 1;
    EXPECT_TRUE(threadGroove(start, 2.5, t, error).IsNull());
    t.clearance = 0;
    t.length = 0;
    EXPECT_TRUE(threadGroove(start, 2.5, t, error).IsNull());
}

// ---- Thread features in a part ----

namespace {

double centreZ(const TopoDS_Shape& s) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(s, props);
    return props.CentreOfMass().Z();
}

} // namespace

TEST(ThreadFeature, StartsWhereAsked) {
    // A 6 mm rod 20 long on Front (along +Z), threaded 6 mm at one end or the other, or 4 mm in.
    const auto part = [](bool flip, double offset) {
        bl::doc::PartModel m;
        auto& rod = m.features.emplace_back();
        rod.type = bl::doc::FeatureType::Primitive;
        rod.primitive.kind = bl::doc::PrimitiveKind::Cylinder;
        rod.primitive.diameter = 6;
        rod.primitive.height = 20;
        bl::doc::rebuild(m);
        const auto& body = m.bodies.front().named;
        auto& t = m.features.emplace_back();
        t.type = bl::doc::FeatureType::Thread;
        t.name = QStringLiteral("Thread1");
        t.thread.face = bl::kernel::referenceTo(body, body.find(bl::doc::namingKey(rod.id) + "/Side").at(0));
        t.thread.fullLength = false;
        t.thread.length = 6;
        t.thread.flip = flip;
        t.thread.offset = offset;
        bl::doc::rebuild(m);
        EXPECT_EQ(t.state, bl::doc::FeatureState::Ok) << t.message.toStdString();
        return centreZ(m.bodies.front().shape);
    };
    const double bottom = part(false, 0), top = part(true, 0), inward = part(false, 4);
    // Material comes off where the thread is: the centre of mass moves away from that end.
    EXPECT_GT(bottom, 10.1);
    EXPECT_LT(top, 9.9);
    EXPECT_NEAR(bottom - 10, 10 - top, 0.02);
    EXPECT_GT(inward, 10);
    EXPECT_LT(inward, bottom);
}
