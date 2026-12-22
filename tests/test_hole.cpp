// Hole: the kernel's hole solids, holes drilled at a sketch's points (plain, counterbored,
// countersunk, blind or through), following the sketch, misses, patterns of holes, and saving.

#include "doc/HoleTables.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <algorithm>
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
    h.counterboreDepth = 4.0;
    h.counterboreDiameter = 1e300;
    EXPECT_TRUE(kernel::holeSolid(down, h, "H", &error).isNull());
    EXPECT_NE(error.find("larger than the largest model"), std::string::npos) << error;
}

// A blind hole 1e300 deep came out as a solid that cut the whole plate away, and said it was built.
TEST(Hole, SizesBeyondTheLargestModelAreRefused) {
    for (const bool deep : {true, false}) {
        doc::HoleParams params;
        params.throughAll = false;
        (deep ? params.depth : params.diameter) = 1e300;
        Part p = makePlate({P2{20, 20}}, params);
        const doc::Feature* f = p.m.feature(p.hole);
        EXPECT_EQ(f->state, doc::FeatureState::Error);
        EXPECT_NE(f->message.indexOf(QStringLiteral("larger than the largest model")), -1) << f->message.toStdString();
        ASSERT_EQ(p.m.bodies.size(), 1u);
        EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate, 1e-3);
    }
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

TEST(Hole, TappedWithACosmeticThread) {
    doc::HoleParams params;
    params.type = doc::HoleType::Tapped;
    const doc::ThreadSize* m6 = doc::findThread(doc::HoleStandard::Metric, QStringLiteral("M6x1"));
    ASSERT_NE(m6, nullptr);
    params.thread = QStringLiteral("M6x1");
    params.diameter = m6->tapDrill;
    params.threadDiameter = m6->major;
    params.threadPitch = m6->pitch;
    params.throughAll = false;
    params.depth = 8.0;
    params.threadDepth = 6.0;
    Part p = makePlate({P2{20, 20}, P2{40, 20}}, params);
    const doc::Feature* f = p.m.feature(p.hole);
    ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
    // Drilled at the tap drill; the thread is not modelled.
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), kPlate - 2.0 * (cylinder(5.0, 8.0) + cone(5.0, 118.0)), 1e-3);
    ASSERT_EQ(p.m.threads.size(), 2u);
    for (const doc::BuiltThread& t : p.m.threads) {
        EXPECT_EQ(t.feature, p.hole);
        EXPECT_NEAR(t.diameter, 6.0, 1e-12);
        EXPECT_NEAR(t.length, 6.0, 1e-12);
        EXPECT_NEAR(t.axis.Location().Z(), 10.0, 1e-9);
        EXPECT_NEAR(t.axis.Direction().Z(), -1.0, 1e-12);
    }
    EXPECT_EQ(doc::holeCallout(f->hole, 2), QStringLiteral("2× Ø5 ↧ 8, M6x1 ↧ 6"));

    // Through, threaded the whole way: the thread runs right through the plate.
    p.m.feature(p.hole)->hole.throughAll = true;
    p.m.feature(p.hole)->hole.threadThrough = true;
    doc::rebuild(p.m);
    ASSERT_EQ(p.m.threads.size(), 2u);
    EXPECT_NEAR(p.m.threads.front().length, 10.0, 1e-9);
    EXPECT_EQ(doc::holeCallout(p.m.feature(p.hole)->hole, 2), QStringLiteral("2× M6x1 THRU"));

    // Saved and loaded.
    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("tapped.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(p.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    ASSERT_NE(loaded.model.feature(p.hole), nullptr);
    EXPECT_TRUE(loaded.model.feature(p.hole)->hole == p.m.feature(p.hole)->hole);
    EXPECT_EQ(loaded.model.threads.size(), 2u);

    // Refused: a thread no wider than its drill, or deeper than a blind hole.
    doc::HoleParams& h = p.m.feature(p.hole)->hole;
    h.threadDiameter = 5.0;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Error);
    EXPECT_NE(p.m.feature(p.hole)->message.indexOf(QStringLiteral("wider")), -1);
    EXPECT_TRUE(p.m.threads.empty());
    h.threadDiameter = 1e300;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Error);
    EXPECT_TRUE(p.m.threads.empty());
    h.threadDiameter = 6.0;
    h.throughAll = false;
    h.threadThrough = false;
    h.threadDepth = 9.0;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.hole)->state, doc::FeatureState::Error);
    EXPECT_NE(p.m.feature(p.hole)->message.indexOf(QStringLiteral("deeper")), -1);
}

TEST(Hole, InchSizesAndCallouts) {
    const doc::ThreadSize* quarter = doc::findThread(doc::HoleStandard::Inch, QStringLiteral("1/4-20 UNC"));
    ASSERT_NE(quarter, nullptr);
    EXPECT_NEAR(quarter->major, 6.35, 1e-12);
    EXPECT_NEAR(quarter->pitch, 25.4 / 20.0, 1e-12);
    EXPECT_NEAR(quarter->tapDrill, 0.201 * 25.4, 1e-12);
    const doc::ClearanceSize* clear = doc::findClearance(doc::HoleStandard::Inch, QStringLiteral("1/4"));
    ASSERT_NE(clear, nullptr);
    EXPECT_NEAR(clear->clearance, 0.266 * 25.4, 1e-12);
    EXPECT_EQ(doc::findThread(doc::HoleStandard::Metric, QStringLiteral("1/4-20 UNC")), nullptr);
    EXPECT_EQ(doc::standardCountersinkAngle(doc::HoleStandard::Inch), 82.0);
    // Every size is a real hole: the recess wider than the bore, the thread wider than its drill.
    for (const doc::HoleStandard s : {doc::HoleStandard::Metric, doc::HoleStandard::Inch}) {
        for (const doc::ClearanceSize& c : doc::clearanceSizes(s)) {
            EXPECT_GT(c.counterbore, c.clearance) << c.name;
            EXPECT_GT(c.countersink, c.clearance) << c.name;
        }
        for (const doc::ThreadSize& t : doc::threadSizes(s)) {
            EXPECT_GT(t.major, t.tapDrill) << t.name;
            EXPECT_GT(t.tapDrill, t.major - 1.3 * t.pitch) << t.name; // about 75% thread
        }
    }

    doc::HoleParams p;
    p.standard = doc::HoleStandard::Inch;
    p.type = doc::HoleType::Tapped;
    p.thread = QStringLiteral("1/4-20 UNC");
    p.diameter = quarter->tapDrill;
    p.threadDiameter = quarter->major;
    p.throughAll = false;
    p.depth = 0.3 * 25.4;
    p.threadDepth = 0.25 * 25.4;
    EXPECT_EQ(doc::holeCallout(p), QStringLiteral("Ø.201 ↧ .300, 1/4-20 UNC ↧ .250"));

    doc::HoleParams m; // metric, through
    m.type = doc::HoleType::Counterbore;
    EXPECT_EQ(doc::holeCallout(m, 4), QStringLiteral("4× Ø6.6 THRU, ⌴ Ø11 ↧ 6.4"));
    m.type = doc::HoleType::Countersink;
    EXPECT_EQ(doc::holeCallout(m), QStringLiteral("Ø6.6 THRU, ⌵ Ø13.7 × 90°"));
}

namespace {

// An M6 tapped hole through the plate at (10, 10).
doc::HoleParams tappedM6() {
    doc::HoleParams h;
    h.type = doc::HoleType::Tapped;
    h.thread = QStringLiteral("M6x1");
    h.diameter = 5.0;
    h.threadDiameter = 6.0;
    h.threadThrough = true;
    return h;
}

doc::Feature& addAfter(Part& p, doc::FeatureType type, const QString& name) {
    doc::Feature f;
    f.type = type;
    f.name = name;
    p.m.features.push_back(f);
    return p.m.features.back();
}

bool threadAt(const doc::PartModel& m, double x, double y, double z) {
    return std::any_of(m.threads.begin(), m.threads.end(), [&](const doc::BuiltThread& t) {
        return t.axis.Location().Distance(gp_Pnt(x, y, z)) < 1e-6 && std::abs(t.length - 10.0) < 1e-6;
    });
}

} // namespace

TEST(Hole, ThreadsFollowPatternsMirrorsAndMoves) {
    // Patterned hole feature: every copy that cuts is tapped.
    {
        Part p = makePlate({P2{10, 10}}, tappedM6());
        doc::Feature& pattern = addAfter(p, doc::FeatureType::Pattern, QStringLiteral("Pattern1"));
        pattern.pattern.features = {p.hole};
        pattern.pattern.direction.standard = 0;
        pattern.pattern.spacing = 20.0;
        pattern.pattern.count = 4;
        doc::rebuild(p.m);
        ASSERT_EQ(p.m.threads.size(), 4u);
        for (int i = 0; i < 4; ++i) {
            EXPECT_TRUE(threadAt(p.m, 10.0 + 20.0 * i, 10.0, 10.0)) << i;
        }
        // A copy off the end of the plate cuts nothing, so it has no thread.
        p.m.features.back().pattern.spacing = 40.0;
        doc::rebuild(p.m);
        EXPECT_EQ(p.m.threads.size(), 3u);
    }
    // Mirrored hole feature, about the Right plane moved to x = 50.
    {
        Part p = makePlate({P2{10, 10}}, tappedM6());
        doc::Feature& plane = addAfter(p, doc::FeatureType::Plane, QStringLiteral("Plane1"));
        plane.plane.base.standard = 2;
        plane.plane.distance = 50.0;
        const QUuid planeId = plane.id;
        doc::Feature& mirror = addAfter(p, doc::FeatureType::Mirror, QStringLiteral("Mirror1"));
        mirror.mirror.plane.feature = planeId;
        mirror.mirror.features = {p.hole};
        doc::rebuild(p.m);
        ASSERT_EQ(p.m.feature(mirror.id)->state, doc::FeatureState::Ok) << p.m.feature(mirror.id)->message.toStdString();
        EXPECT_EQ(p.m.threads.size(), 2u);
        EXPECT_TRUE(threadAt(p.m, 90.0, 10.0, 10.0));
    }
    // Moving a body takes its threads along; copying copies them; mirroring a body mirrors them.
    {
        Part p = makePlate({P2{10, 10}}, tappedM6());
        const QUuid body = p.m.bodies.front().id;
        doc::Feature& move = addAfter(p, doc::FeatureType::Move, QStringLiteral("Move1"));
        move.move.bodies = {body};
        move.move.dz = 5.0;
        doc::rebuild(p.m);
        ASSERT_EQ(p.m.threads.size(), 1u);
        EXPECT_TRUE(threadAt(p.m, 10.0, 10.0, 15.0));
        p.m.features.back().move.copy = true;
        p.m.features.back().move.dz = 20.0;
        doc::rebuild(p.m);
        ASSERT_EQ(p.m.threads.size(), 2u);
        EXPECT_TRUE(threadAt(p.m, 10.0, 10.0, 10.0));
        EXPECT_TRUE(threadAt(p.m, 10.0, 10.0, 30.0));

        doc::Feature& mirror = addAfter(p, doc::FeatureType::Mirror, QStringLiteral("Mirror1"));
        mirror.mirror.plane.standard = 2; // Right: x = 0
        mirror.mirror.bodies = {body};
        doc::rebuild(p.m);
        EXPECT_EQ(p.m.threads.size(), 3u);
        EXPECT_TRUE(threadAt(p.m, -10.0, 10.0, 10.0));
    }
}

namespace {

// A box drawn on the Front plane from `a` to `b` and extruded `depth` (down, under the plate, with
// `down`), put in the history at `at`. Its body's id.
QUuid addBox(Part& p, P2 a, P2 b, double depth, bool down, bool merge, int at) {
    doc::SketchFeature sk;
    sk.name = sk.planeName = QStringLiteral("SketchBox");
    sk.plane = doc::standardPlane(0);
    sketch::addRectangle(sk.sketch, a, b);
    doc::Feature entry;
    entry.id = sk.id;
    entry.type = doc::FeatureType::Sketch;
    doc::Feature box;
    box.type = doc::FeatureType::Extrude;
    box.name = QStringLiteral("Box");
    box.body = QUuid::createUuid();
    box.extrude.sketch = sk.id;
    box.extrude.depth = depth;
    box.extrude.reverse = down;
    box.extrude.merge = merge;
    p.m.sketches.push_back(std::move(sk));
    p.m.features.insert(p.m.features.begin() + at, {entry, box});
    return box.body;
}

// The length of the thread whose mouth is at (x, y, z), or -1 if there is none.
double threadLength(const doc::PartModel& m, double x, double y, double z) {
    for (const doc::BuiltThread& t : m.threads) {
        if (t.axis.Location().Distance(gp_Pnt(x, y, z)) < 1e-6) {
            return t.length;
        }
    }
    return -1.0;
}

} // namespace

TEST(Hole, CopiedThreadsAreAsDeepAsTheMaterialWhereTheyLand) {
    // The plate is 20 thick (10 more underneath) from x = 40 to 60.
    const auto thickened = [](const doc::HoleParams& params) {
        Part p = makePlate({P2{10, 10}}, params);
        addBox(p, P2{40, 0}, P2{60, 40}, 10.0, true, true, p.m.featureIndex(p.hole));
        return p;
    };
    for (const bool through : {true, false}) {
        doc::HoleParams params = tappedM6();
        params.threadThrough = through;
        params.threadDepth = 15.0;
        const double deep = through ? 20.0 : 15.0;

        Part p = thickened(params);
        doc::Feature& pattern = addAfter(p, doc::FeatureType::Pattern, QStringLiteral("Pattern1"));
        pattern.pattern.features = {p.hole};
        pattern.pattern.direction.standard = 0;
        pattern.pattern.spacing = 40.0;
        pattern.pattern.count = 2;
        doc::rebuild(p.m);
        ASSERT_EQ(p.m.threads.size(), 2u);
        EXPECT_NEAR(threadLength(p.m, 10, 10, 10), 10.0, 1e-6);
        EXPECT_NEAR(threadLength(p.m, 50, 10, 10), deep, 1e-6);

        Part q = thickened(params);
        doc::Feature& plane = addAfter(q, doc::FeatureType::Plane, QStringLiteral("Plane1"));
        plane.plane.base.standard = 2;
        plane.plane.distance = 30.0;
        const QUuid planeId = plane.id;
        doc::Feature& mirror = addAfter(q, doc::FeatureType::Mirror, QStringLiteral("Mirror1"));
        mirror.mirror.plane.feature = planeId;
        mirror.mirror.features = {q.hole};
        doc::rebuild(q.m);
        ASSERT_EQ(q.m.threads.size(), 2u);
        EXPECT_NEAR(threadLength(q.m, 50, 10, 10), deep, 1e-6);
    }
}

TEST(Hole, AThreadGoesWhenItsHoleDoes) {
    const auto threadsAfter = [](const std::function<void(Part&)>& change) {
        Part p = makePlate({P2{10, 10}}, tappedM6());
        EXPECT_EQ(p.m.threads.size(), 1u);
        change(p);
        doc::rebuild(p.m);
        return p.m.threads.size();
    };
    const auto combine = [](Part& p, doc::CombineOp op, const QUuid& target, const QUuid& tool) {
        doc::Feature& f = addAfter(p, doc::FeatureType::Combine, QStringLiteral("Combine1"));
        f.combine.op = op;
        f.combine.target = target;
        f.combine.tools = {tool};
    };
    const auto plateBody = [](const Part& p) { return p.m.feature(p.plate)->body; };
    const auto atEnd = [](const Part& p) { return static_cast<int>(p.m.features.size()); };

    // A boss that fills the hole.
    EXPECT_EQ(threadsAfter([&](Part& p) { addBox(p, P2{5, 5}, P2{15, 15}, 10.0, false, true, atEnd(p)); }), 0u);
    // A boss elsewhere.
    EXPECT_EQ(threadsAfter([&](Part& p) { addBox(p, P2{70, 5}, P2{90, 15}, 10.0, false, true, atEnd(p)); }), 1u);
    // A body subtracted over the hole takes the threaded material with it.
    EXPECT_EQ(threadsAfter([&](Part& p) {
                  const QUuid box = addBox(p, P2{0, 0}, P2{20, 20}, 10.0, false, false, atEnd(p));
                  combine(p, doc::CombineOp::Subtract, plateBody(p), box);
              }),
              0u);
    // One added elsewhere leaves it.
    EXPECT_EQ(threadsAfter([&](Part& p) {
                  const QUuid box = addBox(p, P2{70, 0}, P2{90, 40}, 10.0, false, false, atEnd(p));
                  combine(p, doc::CombineOp::Add, plateBody(p), box);
              }),
              1u);
    // The tapped plate used up as the tool of a subtract.
    EXPECT_EQ(threadsAfter([&](Part& p) {
                  const QUuid box = addBox(p, P2{0, 0}, P2{100, 40}, 50.0, false, false, atEnd(p));
                  combine(p, doc::CombineOp::Subtract, box, plateBody(p));
              }),
              0u);
}
