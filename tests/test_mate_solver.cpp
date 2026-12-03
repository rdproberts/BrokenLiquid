// The mate solver on plain geometry (ADR 0005): each mate type, remaining freedom, redundant and
// conflicting mates, clusters and dragging.

#include "assembly/MateSolver.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <random>

using namespace bl::assembly;
using namespace bl::assembly::solver;
using Kind = Primitive::Kind;

namespace {

Primitive plane(Vec3 p, Vec3 n) { return {Kind::Plane, p, n.normalized(), 0.0}; }
Primitive cylinder(Vec3 p, Vec3 d, double r) { return {Kind::Cylinder, p, d.normalized(), r}; }
Primitive sphere(Vec3 c, double r) { return {Kind::Sphere, c, Vec3::UnitZ(), r}; }
Primitive line(Vec3 p, Vec3 d) { return {Kind::Line, p, d.normalized(), 0.0}; }

Mate mate(MateType type, int a, Primitive ga, int b, Primitive gb, double value = 0.0) {
    Mate m;
    m.type = type;
    m.parts = {a, b};
    m.geometry = {ga, gb};
    m.value = value;
    return m;
}

// Sets each mate's alignment and flip to the ones closest to where the parts are now, as the app
// does when a mate is made.
void orient(std::vector<Mate>& mates, const std::vector<Part>& parts) {
    for (Mate& m : mates) {
        const Orientation o = closestOrientation(m, parts);
        m.alignment = o.alignment;
        m.flip = o.flip;
    }
}

Part floatingAt(Vec3 position, Eigen::Quaterniond rotation = Eigen::Quaterniond::Identity()) {
    Part p;
    p.pose.position = position;
    p.pose.rotation = rotation;
    return p;
}

// The pin of ADR 0005's spike: shaft along local +Z below the head, head underside at z = 0
// facing -Z. The block (the assembly itself): top at z = 10, hole axis at (20, 10) along Z.
const Primitive kBlockTop = plane({0, 0, 10}, {0, 0, 1});
const Primitive kHole = cylinder({20, 10, 0}, {0, 0, 1}, 3.0);
const Primitive kPinShaft = cylinder({0, 0, -5}, {0, 0, 1}, 3.0);
const Primitive kHeadUnderside = plane({0, 0, 0}, {0, 0, -1});

std::vector<Mate> pinInHole() {
    return {mate(MateType::Concentric, -1, kHole, 0, kPinShaft), mate(MateType::Coincident, -1, kBlockTop, 0, kHeadUnderside)};
}

} // namespace

TEST(MateSolver, PinInHoleKeepsOneFreedom) {
    std::vector<Part> parts{floatingAt({3, -4, 25}, Eigen::Quaterniond(Eigen::AngleAxisd(0.3, Vec3(1, 1, 0).normalized())))};
    std::vector<Mate> mates = pinInHole();
    orient(mates, parts);
    const Result r = solve(parts, mates);
    ASSERT_TRUE(r.solved);
    const Pose& pin = r.poses[0];
    EXPECT_NEAR((pin.point({0, 0, 0}) - Vec3(20, 10, 10)).norm(), 0.0, 1e-6);
    EXPECT_NEAR(std::abs(pin.direction(Vec3::UnitZ()).z()), 1.0, 1e-9);
    EXPECT_EQ(r.freedom[0], 1); // it can still spin about the hole's axis
    EXPECT_EQ(r.mates[0], MateStatus::Ok);
    EXPECT_EQ(r.mates[1], MateStatus::Ok);
}

TEST(MateSolver, ConvergesFromRandomStarts) {
    std::mt19937 random(7);
    std::uniform_real_distribution<double> offset(-60.0, 60.0), angle(-3.0, 3.0);
    int solved = 0;
    for (int run = 0; run < 100; ++run) {
        const Vec3 axis = Vec3(angle(random), angle(random), angle(random));
        std::vector<Part> parts{floatingAt({offset(random), offset(random), offset(random)},
                                           Eigen::Quaterniond(Eigen::AngleAxisd(axis.norm(), axis.normalized())))};
        std::vector<Mate> mates = pinInHole();
        orient(mates, parts);
        const Result r = solve(parts, mates);
        if (r.solved && (r.poses[0].point({0, 0, 0}) - Vec3(20, 10, 10)).norm() < 1e-6) {
            ++solved;
        }
    }
    EXPECT_EQ(solved, 100);
}

TEST(MateSolver, LockLeavesNoFreedom) {
    std::vector<Part> parts{floatingAt({1, 2, 3})};
    Mate m;
    m.type = MateType::Lock;
    m.parts = {0, -1};
    // The part's origin, X and Y points stay where they are in the assembly's coordinates.
    m.lockFirst = {Vec3(0, 0, 0), Vec3(1, 0, 0), Vec3(0, 1, 0)};
    m.lockSecond = {Vec3(5, 5, 5), Vec3(5, 6, 5), Vec3(4, 5, 5)}; // turned 90 degrees about Z
    const Result r = solve(parts, {m});
    ASSERT_TRUE(r.solved);
    EXPECT_EQ(r.freedom[0], 0);
    EXPECT_NEAR((r.poses[0].point({1, 0, 0}) - Vec3(5, 6, 5)).norm(), 0.0, 1e-6);
}

TEST(MateSolver, DistanceAngleAndTangent) {
    // A plate (part 0) whose bottom face sits 5 mm above the assembly's top plane.
    {
        std::vector<Part> parts{floatingAt({0, 0, 20})};
        std::vector<Mate> mates{mate(MateType::Distance, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, -1}), 5.0)};
        orient(mates, parts);
        const Result r = solve(parts, mates);
        ASSERT_TRUE(r.solved);
        EXPECT_NEAR(r.poses[0].position.z(), 5.0, 1e-6); // the side it started on
        EXPECT_EQ(r.freedom[0], 3);                       // slides in the plane, turns about its normal
    }
    // A flap at 30 degrees to the ground plane.
    {
        std::vector<Part> parts{floatingAt({0, 0, 0}, Eigen::Quaterniond(Eigen::AngleAxisd(0.4, Vec3::UnitX())))};
        std::vector<Mate> mates{mate(MateType::Angle, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, 1}), 30.0)};
        orient(mates, parts);
        const Result r = solve(parts, mates);
        ASSERT_TRUE(r.solved);
        const double degrees = std::acos(r.poses[0].direction(Vec3::UnitZ()).z()) * 180.0 / std::numbers::pi;
        EXPECT_NEAR(degrees, 30.0, 1e-6);
        EXPECT_EQ(r.freedom[0], 5);
    }
    // A roller (cylinder radius 4 along X) resting on the ground plane.
    {
        std::vector<Part> parts{floatingAt({0, 0, 9})};
        std::vector<Mate> mates{mate(MateType::Tangent, -1, plane({0, 0, 0}, {0, 0, 1}), 0, cylinder({0, 0, 0}, {1, 0, 0}, 4.0))};
        orient(mates, parts);
        const Result r = solve(parts, mates);
        ASSERT_TRUE(r.solved);
        EXPECT_NEAR(r.poses[0].position.z(), 4.0, 1e-6);
        EXPECT_NEAR(r.poses[0].direction(Vec3::UnitX()).z(), 0.0, 1e-9);
        EXPECT_EQ(r.freedom[0], 4);
    }
    // A ball resting on another ball.
    {
        std::vector<Part> parts{floatingAt({1, 0, 30})};
        std::vector<Mate> mates{mate(MateType::Tangent, -1, sphere({0, 0, 0}, 10.0), 0, sphere({0, 0, 0}, 5.0))};
        orient(mates, parts);
        const Result r = solve(parts, mates);
        ASSERT_TRUE(r.solved);
        EXPECT_NEAR(r.poses[0].position.norm(), 15.0, 1e-6);
    }
}

TEST(MateSolver, ParallelPerpendicularAndLines) {
    std::vector<Part> parts{floatingAt({0, 0, 0}, Eigen::Quaterniond(Eigen::AngleAxisd(0.7, Vec3(1, 2, 3).normalized())))};
    std::vector<Mate> mates{mate(MateType::Parallel, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, 1})),
                            mate(MateType::Perpendicular, -1, line({0, 0, 0}, {1, 0, 0}), 0, line({0, 0, 0}, {1, 0, 0}))};
    orient(mates, parts);
    const Result r = solve(parts, mates);
    ASSERT_TRUE(r.solved);
    EXPECT_NEAR(std::abs(r.poses[0].direction(Vec3::UnitZ()).z()), 1.0, 1e-9);
    EXPECT_NEAR(r.poses[0].direction(Vec3::UnitX()).x(), 0.0, 1e-9);
    EXPECT_EQ(r.freedom[0], 3); // the turns are fixed, it can still slide anywhere
}

TEST(MateSolver, RedundantAndConflictingMates) {
    // The same coincident mate twice: the second adds nothing.
    {
        std::vector<Part> parts{floatingAt({0, 0, 3})};
        std::vector<Mate> mates{mate(MateType::Coincident, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, -1})),
                                mate(MateType::Coincident, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, -1}))};
        orient(mates, parts);
        const Result r = solve(parts, mates);
        EXPECT_TRUE(r.solved);
        EXPECT_EQ(r.mates[0], MateStatus::Ok);
        EXPECT_EQ(r.mates[1], MateStatus::Redundant);
    }
    // Coincident and 5 mm apart on the same faces: the newer one conflicts and is left out.
    {
        std::vector<Part> parts{floatingAt({0, 0, 3})};
        std::vector<Mate> mates{mate(MateType::Coincident, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, -1})),
                                mate(MateType::Distance, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, -1}), 5.0)};
        orient(mates, parts);
        const Result r = solve(parts, mates);
        EXPECT_FALSE(r.solved);
        EXPECT_EQ(r.mates[0], MateStatus::Ok);
        EXPECT_EQ(r.mates[1], MateStatus::Conflicting);
        EXPECT_EQ(r.with[1], std::vector<int>{0});
        EXPECT_NEAR(r.poses[0].position.z(), 0.0, 1e-6); // the first one holds
    }
    // A mate type that does not join the geometry.
    {
        std::vector<Part> parts{floatingAt({0, 0, 3})};
        const Result r = solve(parts, {mate(MateType::Concentric, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, 1}))});
        EXPECT_EQ(r.mates[0], MateStatus::Unsupported);
        EXPECT_EQ(r.freedom[0], 6);
    }
    std::string why;
    EXPECT_FALSE(supports(MateType::Concentric, Kind::Plane, Kind::Plane, &why));
    EXPECT_FALSE(why.empty());
    EXPECT_TRUE(supports(MateType::Concentric, Kind::Circle, Kind::Cylinder));
    EXPECT_TRUE(supports(MateType::Tangent, Kind::Cylinder, Kind::Plane));
    EXPECT_FALSE(supports(MateType::Angle, Kind::Point, Kind::Plane));
}

TEST(MateSolver, ChainsOfFloatingParts) {
    // Part 0: a block held flat on the ground and against two walls (fully placed). Part 1: a
    // shaft concentric with the block's bore (can still slide and spin).
    std::vector<Part> parts{floatingAt({7, -3, 2}), floatingAt({40, 40, 40}, Eigen::Quaterniond(Eigen::AngleAxisd(1.0, Vec3::UnitY())))};
    parts[0].pivot = Vec3(10, 10, 10);
    std::vector<Mate> mates{
        mate(MateType::Coincident, -1, plane({0, 0, 0}, {0, 0, 1}), 0, plane({0, 0, 0}, {0, 0, -1})),
        mate(MateType::Coincident, -1, plane({0, 0, 0}, {1, 0, 0}), 0, plane({0, 0, 0}, {-1, 0, 0})),
        mate(MateType::Coincident, -1, plane({0, 0, 0}, {0, 1, 0}), 0, plane({0, 0, 0}, {0, -1, 0})),
        mate(MateType::Concentric, 0, cylinder({10, 10, 0}, {0, 0, 1}, 4.0), 1, cylinder({0, 0, 0}, {1, 0, 0}, 4.0)),
    };
    orient(mates, parts);
    const Result r = solve(parts, mates);
    ASSERT_TRUE(r.solved);
    EXPECT_EQ(r.freedom[0], 0);
    EXPECT_EQ(r.freedom[1], 2);
    const Vec3 shaftAxis = r.poses[1].direction(Vec3::UnitX());
    EXPECT_NEAR(std::abs(shaftAxis.z()), 1.0, 1e-9);
    const Vec3 onAxis = r.poses[1].point({0, 0, 0});
    EXPECT_NEAR(onAxis.x(), 10.0, 1e-6);
    EXPECT_NEAR(onAxis.y(), 10.0, 1e-6);
}

TEST(MateSolver, DraggingMovesOnlyWithinTheFreedomLeft) {
    std::vector<Part> parts{floatingAt({20, 10, 10})};
    std::vector<Mate> mates = pinInHole();
    orient(mates, parts);
    const Result placed = solve(parts, mates);
    ASSERT_TRUE(placed.solved);
    parts[0].pose = placed.poses[0];
    // Pull a point 10 mm off the axis (local +X) towards +Y: the pin spins, nothing else.
    Target pull{0, Vec3(10, 0, 0), Vec3(20, 30, 10)};
    const Result r = solve(parts, mates, pull);
    ASSERT_TRUE(r.solved);
    EXPECT_NEAR((r.poses[0].point({0, 0, 0}) - Vec3(20, 10, 10)).norm(), 0.0, 1e-6);
    const Vec3 arm = r.poses[0].point({10, 0, 0}) - Vec3(20, 10, 10);
    EXPECT_NEAR(arm.normalized().y(), 1.0, 1e-9); // turned to face the target
    EXPECT_LT(r.iterations, 100);

    // Seen along a slanted line, a sliding part goes to where it crosses that line, however far off
    // the target is along it: the point grabbed stays under the pointer.
    std::vector<Part> slider{floatingAt({0, 0, 0})};
    std::vector<Mate> rails{
        mate(MateType::Coincident, 0, plane({0, 0, 0}, {0, 0, 1}), -1, plane({0, 0, 0}, {0, 0, 1})),
        mate(MateType::Coincident, 0, plane({0, 0, 0}, {0, 1, 0}), -1, plane({0, 0, 0}, {0, 1, 0})),
    };
    const Vec3 sight = Vec3(1, 1, 1).normalized();
    const Result slid = solve(slider, rails, Target{0, Vec3(0, 0, 0), Vec3(25, 0, 0) - 40.0 * sight, sight});
    ASSERT_TRUE(slid.solved);
    EXPECT_NEAR((slid.poses[0].point({0, 0, 0}) - Vec3(25, 0, 0)).norm(), 0.0, 1e-6);
}
