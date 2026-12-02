// Hole: the kernel's hole solids, holes drilled at a sketch's points (plain, counterbored,
// countersunk, blind or through), following the sketch, misses, patterns of holes, and saving.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <functional>
#include <numbers>

using namespace bl;
using sketch::P2;

namespace {

constexpr double kPi = std::numbers::pi;

int namedWith(const kernel::NamedShape& shape, const std::string& suffix) {
    int n = 0;
    for (const auto& [face, name] : shape.faces) {
        n += name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    }
    return n;
}

double volumeOf(const doc::Body& b) { return kernel::computeStats(b.shape).volume; }

double cylinder(double d, double h) { return kPi * 0.25 * d * d * h; }
double cone(double d, double angle) { // the drill point under a bore of diameter d
    const double r = 0.5 * d;
    return kPi * r * r * (r / std::tan(0.5 * angle * kPi / 180.0)) / 3.0;
}
double frustum(double d1, double d2, double h) {
    const double a = 0.5 * d1, b = 0.5 * d2;
    return kPi * h * (a * a + a * b + b * b) / 3.0;
}

// A 100 x 40 x 10 plate (extruded from the Front plane), a sketch on its top face holding
// `points`, and a hole feature on that sketch.
struct Part {
    doc::PartModel m;
    QUuid plate, sketch, hole;
};
Part makePlate(const std::vector<P2>& points, const doc::HoleParams& params,
               const std::function<void(sketch::Sketch&)>& more = {}) {
    Part p;
    doc::SketchFeature base;
    base.name = base.planeName = QStringLiteral("Sketch1");
    base.plane = doc::standardPlane(0);
    sketch::addRectangle(base.sketch, P2{0, 0}, P2{100, 40});
    doc::Feature baseEntry;
    baseEntry.id = base.id;
    baseEntry.type = doc::FeatureType::Sketch;
    p.m.features.push_back(baseEntry);
    p.m.sketches.push_back(std::move(base));

    doc::Feature boss;
    boss.type = doc::FeatureType::Extrude;
    boss.name = QStringLiteral("Extrude1");
    boss.body = QUuid::createUuid();
    boss.extrude.sketch = baseEntry.id;
    boss.extrude.depth = 10.0;
    p.plate = boss.id;
    p.m.features.push_back(boss);

    doc::SketchFeature top;
    top.name = QStringLiteral("Sketch2");
    top.planeName = QStringLiteral("Face of Extrude1");
    top.plane = gp_Ax3(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    kernel::FaceRef face;
    face.name = doc::namingKey(boss.id) + "/EndCap";
    top.face = face;
    for (const P2& at : points) {
        top.sketch.addPoint(at.x, at.y);
    }
    if (more) {
        more(top.sketch);
    }
    doc::Feature topEntry;
    topEntry.id = top.id;
    topEntry.type = doc::FeatureType::Sketch;
    p.sketch = top.id;
    p.m.features.push_back(topEntry);
    p.m.sketches.push_back(std::move(top));

    doc::Feature hole;
    hole.type = doc::FeatureType::Hole;
    hole.name = QStringLiteral("Hole1");
    hole.hole = params;
    hole.hole.sketch = p.sketch;
    p.hole = hole.id;
    p.m.features.push_back(hole);
    doc::rebuild(p.m);
    return p;
}

constexpr double kPlate = 100.0 * 40.0 * 10.0;

} // namespace

TEST(Hole, KernelSolids) {
    const gp_Ax1 down(gp_Pnt(0, 0, 0), gp_Dir(0, 0, -1));
    kernel::HoleShape h;
    h.diameter = 6.0;
    h.depth = 10.0;
    h.tipAngle = 118.0;
    std::string error;
    kernel::NamedShape s = kernel::holeSolid(down, h, "H", &error);
    ASSERT_FALSE(s.isNull()) << error;
    EXPECT_TRUE(kernel::computeStats(s.shape).valid);
    EXPECT_NEAR(kernel::computeStats(s.shape).volume, cylinder(6, 10) + cone(6, 118), 1e-3);
    EXPECT_EQ(namedWith(s, "H/Wall"), 1);
    EXPECT_EQ(namedWith(s, "H/Tip"), 1);
    EXPECT_EQ(namedWith(s, "H/Top"), 1);

    h.kind = kernel::HoleShape::Kind::Counterbore;
    h.tipAngle = 0.0;
    h.counterboreDiameter = 11.0;
    h.counterboreDepth = 4.0;
    s = kernel::holeSolid(down, h, "H", &error);
    ASSERT_FALSE(s.isNull()) << error;
    EXPECT_NEAR(kernel::computeStats(s.shape).volume, cylinder(11, 4) + cylinder(6, 6), 1e-3);
    EXPECT_EQ(namedWith(s, "H/Counterbore"), 1);
    EXPECT_EQ(namedWith(s, "H/CounterboreFloor"), 1);
    EXPECT_EQ(namedWith(s, "H/Bottom"), 1);

    h.kind = kernel::HoleShape::Kind::Countersink;
    h.countersinkDiameter = 12.0;
    h.countersinkAngle = 90.0; // 3 mm deep
    s = kernel::holeSolid(down, h, "H", &error);
    ASSERT_FALSE(s.isNull()) << error;
    EXPECT_NEAR(kernel::computeStats(s.shape).volume, frustum(12, 6, 3) + cylinder(6, 7), 1e-3);
    EXPECT_EQ(namedWith(s, "H/Countersink"), 1);

    // Sizes that make no hole.
    h.countersinkDiameter = 5.0;
    EXPECT_TRUE(kernel::holeSolid(down, h, "H", &error).isNull());
    EXPECT_FALSE(error.empty());
    h.kind = kernel::HoleShape::Kind::Counterbore;
    h.counterboreDepth = 12.0;
    EXPECT_TRUE(kernel::holeSolid(down, h, "H").isNull());
}

TEST(Hole, SimpleThroughHoles) {
    doc::HoleParams params; // 6.6 through
    Part p = makePlate({P2{20, 20}, P2{50, 20}, P2{80, 20}}, params);
    const doc::Feature* f = p.m.feature(p.hole);
    ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 3 * cylinder(6.6, 10), 1e-3);
    EXPECT_EQ(namedWith(p.m.bodies.front().named, "/Wall"), 3);

    // The holes follow the sketch: one point moved off the plate misses.
    p.m.sketch(p.sketch)->sketch.points().back().x = 150.0;
    doc::rebuild(p.m);
    f = p.m.feature(p.hole);
    EXPECT_EQ(f->state, doc::FeatureState::Warning);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 2 * cylinder(6.6, 10), 1e-3);
}

TEST(Hole, OverlappingHoles) {
    // Two holes closer together than their size make one slot-like hole.
    doc::HoleParams params; // 6.6 through
    Part p = makePlate({P2{20, 20}, P2{24, 20}}, params);
    const doc::Feature* f = p.m.feature(p.hole);
    ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 1u);
    const double r = 3.3, d = 4.0;
    const double lens = 2 * r * r * std::acos(d / (2 * r)) - d / 2 * std::sqrt(4 * r * r - d * d);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 2 * cylinder(6.6, 10) + lens * 10.0, 1e-3);
}

TEST(Hole, BeyondTheModelLimit) {
    // An equation can make a hole any size. Two overlapping holes 1,000 km across took the cut
    // hours: holes (and other solids) reaching more than 1 km from the origin are refused.
    doc::HoleParams params;
    Part p = makePlate({P2{20, 20}, P2{35, 20}}, params);
    ASSERT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Ok);
    p.m.equations.push_back({QStringLiteral("Hole1.Diameter"), QStringLiteral("1e9")});
    const auto start = std::chrono::steady_clock::now();
    doc::rebuild(p.m);
    EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 5.0);
    const doc::Feature* f = p.m.feature(p.hole);
    EXPECT_EQ(f->state, doc::FeatureState::Error);
    EXPECT_NE(f->message.indexOf(QStringLiteral("1 km")), -1) << f->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate, 1e-6);

    // A solid made without a boolean is refused at its own feature.
    p.m.equations = {{QStringLiteral("Extrude1.Depth"), QStringLiteral("2e6")}};
    doc::rebuild(p.m);
    const doc::Feature* plate = p.m.feature(p.plate);
    EXPECT_EQ(plate->state, doc::FeatureState::Error);
    EXPECT_NE(plate->message.indexOf(QStringLiteral("1 km")), -1) << plate->message.toStdString();
    EXPECT_TRUE(p.m.bodies.empty());

    // Within the limit, it builds (the equations wrote their values into the features).
    p.m.equations = {{QStringLiteral("Extrude1.Depth"), QStringLiteral("10")},
                     {QStringLiteral("Hole1.Diameter"), QStringLiteral("30")}};
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Ok) << p.m.feature(p.hole)->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 1u);
    EXPECT_TRUE(kernel::withinModelLimit(p.m.bodies.front().shape));
}

TEST(Hole, CounterboredAndCountersunk) {
    doc::HoleParams params;
    params.type = doc::HoleType::Counterbore; // 6.6, 11 x 6.4
    Part p = makePlate({P2{20, 20}, P2{60, 20}}, params);
    ASSERT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Ok) << p.m.feature(p.hole)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 2 * (cylinder(11, 6.4) + cylinder(6.6, 3.6)), 1e-3);

    p.m.feature(p.hole)->hole.type = doc::HoleType::Countersink; // 13.7 at 90 degrees
    doc::rebuild(p.m);
    ASSERT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Ok) << p.m.feature(p.hole)->message.toStdString();
    const double sink = (13.7 - 6.6) / 2.0;
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 2 * (frustum(13.7, 6.6, sink) + cylinder(6.6, 10 - sink)),
                1e-3);
}

TEST(Hole, BlindWithADrillPoint) {
    doc::HoleParams params;
    params.diameter = 5.0;
    params.throughAll = false;
    params.depth = 6.0;
    Part p = makePlate({P2{30, 20}}, params);
    ASSERT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Ok) << p.m.feature(p.hole)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - cylinder(5, 6) - cone(5, 118), 1e-3);

    p.m.feature(p.hole)->hole.tipAngle = 0.0; // flat bottom
    doc::rebuild(p.m);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - cylinder(5, 6), 1e-3);

    // Reversed, it drills out of the top into nothing.
    p.m.feature(p.hole)->hole.reverse = true;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Error);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate, 1e-3);
}

TEST(Hole, AtCircleCentresWithoutPoints) {
    doc::HoleParams params;
    Part p = makePlate({}, params, [](sketch::Sketch& s) {
        s.addCircle(25, 20, 2);
        s.addCircle(75, 20, 2);
    });
    ASSERT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Ok) << p.m.feature(p.hole)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 2 * cylinder(6.6, 10), 1e-3);

    // No points and no circles: an error saying what to add.
    p.m.sketch(p.sketch)->sketch = sketch::Sketch();
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Error);
    EXPECT_FALSE(p.m.feature(p.hole)->message.isEmpty());
}

TEST(Hole, PatternedHoles) {
    doc::HoleParams params;
    Part p = makePlate({P2{10, 10}}, params);
    doc::Feature pattern;
    pattern.type = doc::FeatureType::Pattern;
    pattern.pattern.features = {p.hole};
    pattern.pattern.direction.standard = 0;
    pattern.pattern.spacing = 20.0;
    pattern.pattern.count = 4;
    p.m.features.push_back(pattern);
    doc::rebuild(p.m);
    ASSERT_EQ(p.m.feature(pattern.id)->state, doc::FeatureState::Ok) << p.m.feature(pattern.id)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 4 * cylinder(6.6, 10), 1e-3);
}

TEST(Hole, SavesAndLoads) {
    doc::HoleParams params;
    params.type = doc::HoleType::Countersink;
    params.diameter = 4.5;
    params.countersinkDiameter = 9.2;
    params.countersinkAngle = 82.0;
    params.throughAll = false;
    params.depth = 8.0;
    params.tipAngle = 120.0;
    Part p = makePlate({P2{20, 20}, P2{40, 20}}, params);
    p.m.holeCount = 3;
    ASSERT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Ok) << p.m.feature(p.hole)->message.toStdString();
    const double volume = volumeOf(p.m.bodies.front());

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("hole.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(p.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const doc::Feature* f = loaded.model.feature(p.hole);
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(f->type, doc::FeatureType::Hole);
    EXPECT_TRUE(f->hole == p.m.feature(p.hole)->hole);
    EXPECT_EQ(f->state, doc::FeatureState::Ok);
    EXPECT_EQ(loaded.model.holeCount, 3);
    EXPECT_NEAR(volumeOf(loaded.model.bodies.front()), volume, 1e-6);
    // The hole's sketch is in use: no second feature takes it.
    EXPECT_EQ(loaded.model.consumerOf(p.sketch)->id, p.hole);
}
