// Sweep and Loft: paths from sketches, swept and lofted solids (volumes and face names), cuts,
// following upstream edits, errors, and saving.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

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

int namedWith(const kernel::NamedShape& shape, const std::string& part) {
    int n = 0;
    for (const auto& [face, name] : shape.faces) {
        n += name.find(part) != std::string::npos ? 1 : 0;
    }
    return n;
}

double volumeOf(const doc::Body& b) { return kernel::computeStats(b.shape).volume; }

QUuid addSketch(doc::PartModel& m, int plane, const std::function<void(sketch::Sketch&)>& draw,
                const QUuid& onPlane = {}) {
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
    s.plane = doc::standardPlane(plane);
    s.onPlane = onPlane;
    draw(s.sketch);
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    m.sketches.push_back(std::move(s));
    return entry.id;
}

QUuid addPlane(doc::PartModel& m, double distance) {
    doc::Feature f;
    f.type = doc::FeatureType::Plane;
    f.name = QStringLiteral("Plane%1").arg(m.features.size());
    f.plane.distance = distance;
    m.features.push_back(f);
    return f.id;
}

// The path: up the Y axis 40, a quarter turn of radius 20 to the right, then 40 along X.
void bentPath(sketch::Sketch& s) {
    s.addLine(0, 0, 0, 40);
    s.addArc(20, 40, 20, 60, 0, 40); // counter-clockwise from (20, 60) to (0, 40)
    s.addLine(20, 60, 60, 60);
}

QUuid addSweep(doc::PartModel& m, const QUuid& profile, const QUuid& path, bool cut = false) {
    doc::Feature f;
    f.type = doc::FeatureType::Sweep;
    f.name = cut ? QStringLiteral("SweepCut1") : QStringLiteral("Sweep1");
    f.sweep.profile = profile;
    f.sweep.path = path;
    f.sweep.cut = cut;
    m.features.push_back(f);
    doc::rebuild(m);
    return f.id;
}

QUuid addLoft(doc::PartModel& m, const std::vector<QUuid>& profiles, bool ruled = false) {
    doc::Feature f;
    f.type = doc::FeatureType::Loft;
    f.name = QStringLiteral("Loft1");
    f.loft.profiles = profiles;
    f.loft.ruled = ruled;
    m.features.push_back(f);
    doc::rebuild(m);
    return f.id;
}

} // namespace

TEST(Sweep, PathWireJoinsTheCurves) {
    sketch::Sketch s;
    bentPath(s);
    std::string error;
    const TopoDS_Wire wire = kernel::pathWire(s, doc::standardPlane(0), &error);
    ASSERT_FALSE(wire.IsNull()) << error;
    GProp_GProps props;
    BRepGProp::LinearProperties(wire, props);
    EXPECT_NEAR(props.Mass(), 80.0 + 10.0 * kPi, 1e-6);

    s.addLine(0, 40, -30, 40); // a branch
    EXPECT_TRUE(kernel::pathWire(s, doc::standardPlane(0), &error).IsNull());
    EXPECT_FALSE(error.empty());
}

TEST(Sweep, CircleAlongABentPath) {
    doc::PartModel m;
    const QUuid path = addSketch(m, 0, bentPath);
    const QUuid profile = addSketch(m, 1, [](sketch::Sketch& s) { s.addCircle(0, 0, 5); }); // on Top, at the start
    const QUuid id = addSweep(m, profile, path);
    const doc::Feature* f = m.feature(id);
    ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u);
    // Pappus: the circle's area times the length its centre travels.
    const double expected = kPi * 25.0 * (80.0 + 10.0 * kPi);
    EXPECT_NEAR(volumeOf(m.bodies.front()), expected, 1e-4 * expected);
    EXPECT_TRUE(kernel::computeStats(m.bodies.front().shape).valid);
    const std::string key = doc::namingKey(id);
    EXPECT_EQ(namedWith(m.bodies.front().named, key + "/StartCap"), 1);
    EXPECT_EQ(namedWith(m.bodies.front().named, key + "/EndCap"), 1);
    EXPECT_GE(namedWith(m.bodies.front().named, key + "/Side("), 1);

    // The path gets longer: the sweep follows.
    for (sketch::Point& q : m.sketch(path)->sketch.points()) {
        if (q.x > 59.0) {
            q.x = 80.0;
        }
    }
    doc::rebuild(m);
    const double longer = kPi * 25.0 * (100.0 + 10.0 * kPi);
    EXPECT_NEAR(volumeOf(m.bodies.front()), longer, 1e-4 * longer);
}

TEST(Sweep, KeepNormalConstant) {
    // Up 40, then an eighth of a turn to the right round (20, 40).
    const double r = 20.0, h = r / std::sqrt(2.0);
    doc::PartModel m;
    const QUuid path = addSketch(m, 0, [&](sketch::Sketch& s) {
        s.addLine(0, 0, 0, 40);
        s.addArc(20, 40, 20 - h, 40 + h, 0, 40);
    });
    const QUuid profile = addSketch(m, 1, [](sketch::Sketch& s) { s.addCircle(0, 0, 5); }); // on Top, at the start
    const QUuid id = addSweep(m, profile, path);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    // Following the path (Pappus): the area times the length the centre travels.
    const double area = kPi * 25.0;
    EXPECT_NEAR(volumeOf(m.bodies.front()), area * (40.0 + r * kPi / 4.0), 1e-4 * area * 60.0);

    // Facing up all the way: the circle only moves, so the volume is its area times the rise.
    m.feature(id)->sweep.keepNormal = true;
    doc::rebuild(m);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    EXPECT_NEAR(volumeOf(m.bodies.front()), area * (40.0 + h), 1e-4 * area * 60.0);
    EXPECT_TRUE(kernel::computeStats(m.bodies.front().shape).valid);
    const std::string key = doc::namingKey(id);
    EXPECT_EQ(namedWith(m.bodies.front().named, key + "/EndCap"), 1);
    // The end cap still faces straight up.
    for (const auto& [face, name] : m.bodies.front().named.faces) {
        if (name == key + "/EndCap") {
            BRepAdaptor_Surface surface(face);
            ASSERT_EQ(surface.GetType(), GeomAbs_Plane);
            EXPECT_NEAR(std::abs(surface.Plane().Axis().Direction().Y()), 1.0, 1e-9);
        }
    }

    // A tube: the island is swept the same way and taken out.
    m.sketch(profile)->sketch.addCircle(0, 0, 2);
    doc::rebuild(m);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    EXPECT_NEAR(volumeOf(m.bodies.front()), kPi * 21.0 * (40.0 + h), 1e-4 * area * 60.0);

    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath(QStringLiteral("keep-normal.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, file, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_TRUE(loaded.model.feature(id)->sweep.keepNormal);
}

TEST(Sweep, CutsAChannel) {
    doc::PartModel m;
    // A 100 x 20 x 20 bar along X, and a circle of radius 4 on the Right plane swept along its top edge.
    const QUuid bar = addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 0}, P2{100, 20}); });
    doc::Feature boss;
    boss.type = doc::FeatureType::Extrude;
    boss.body = QUuid::createUuid();
    boss.extrude.sketch = bar;
    boss.extrude.depth = 20.0;
    m.features.push_back(boss);
    const QUuid path = addSketch(m, 0, [](sketch::Sketch& s) { s.addLine(0, 20, 100, 20); });
    // Right plane: sketch X is -Z, sketch Y is Y; the circle sits at z = 0, y = 20.
    const QUuid profile = addSketch(m, 2, [](sketch::Sketch& s) { s.addCircle(0, 20, 4); });
    const QUuid id = addSweep(m, profile, path, true);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    // A quarter of the rod lies in the bar (the corner edge at y = 20, z = 0).
    EXPECT_NEAR(volumeOf(m.bodies.front()), 100.0 * 20.0 * 20.0 - 0.25 * kPi * 16.0 * 100.0, 1e-3);
}

TEST(Sweep, Errors) {
    doc::PartModel m;
    const QUuid path = addSketch(m, 0, bentPath);
    const QUuid id = addSweep(m, path, path);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);
    EXPECT_EQ(m.feature(id)->message.toStdString(), "The profile and the path must be different sketches.");
    // A sweep being made says which sketch to choose, rather than that it was deleted.
    m.feature(id)->sweep.profile = {};
    m.feature(id)->sweep.path = {};
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->message.toStdString(), "Choose the profile sketch.");
    m.feature(id)->sweep.profile = path;
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->message.toStdString(), "Choose the path sketch.");
    m.feature(id)->sweep.path = path;
    // The path has no closed contour to be a profile; a profile sketch as path has gaps.
    m.feature(id)->sweep.profile = addSketch(m, 1, [](sketch::Sketch& s) { s.addCircle(0, 0, 5); });
    std::rotate(m.features.end() - 2, m.features.end() - 1, m.features.end()); // the sketch before the sweep
    m.sketch(path)->sketch.addLine(60, 60, 60, 90);
    m.sketch(path)->sketch.addLine(60, 60, 90, 60); // a fork at the end
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);
    EXPECT_FALSE(m.feature(id)->message.isEmpty());
}

// A profile drawn in the plane the path runs in would be pushed along itself: no solid. It is
// refused at once (the modelling library took half a minute to come back with nothing).
TEST(Sweep, ProfileAlongThePathIsRefusedAtOnce) {
    for (const bool keepNormal : {false, true}) {
        doc::PartModel m;
        const QUuid path = addSketch(m, 0, bentPath);
        const QUuid profile = addSketch(m, 0, [](sketch::Sketch& s) { s.addCircle(30, 20, 5); });
        doc::Feature f;
        f.type = doc::FeatureType::Sweep;
        f.name = QStringLiteral("Sweep1");
        f.sweep.profile = profile;
        f.sweep.path = path;
        f.sweep.keepNormal = keepNormal;
        m.features.push_back(f);
        const auto start = std::chrono::steady_clock::now();
        doc::rebuild(m);
        EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(3));
        const doc::Feature* sweep = m.feature(f.id);
        EXPECT_EQ(sweep->state, doc::FeatureState::Error);
        EXPECT_TRUE(sweep->message.contains(QStringLiteral("along the path"))) << sweep->message.toStdString();
    }
}

TEST(Loft, SquareToSmallerSquare) {
    doc::PartModel m;
    const QUuid bottom = addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{-20, -20}, P2{20, 20}); });
    const QUuid plane = addPlane(m, 30.0);
    const QUuid top =
        addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{-10, -10}, P2{10, 10}); }, plane);
    const QUuid id = addLoft(m, {bottom, top});
    const doc::Feature* f = m.feature(id);
    ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u);
    // A frustum of a pyramid: h/3 (A1 + A2 + sqrt(A1 A2)).
    EXPECT_NEAR(volumeOf(m.bodies.front()), 30.0 / 3.0 * (1600.0 + 400.0 + 800.0), 1e-3);
    const std::string key = doc::namingKey(id);
    EXPECT_EQ(namedWith(m.bodies.front().named, key + "/Side("), 4);
    EXPECT_EQ(namedWith(m.bodies.front().named, key + "/StartCap"), 1);
    EXPECT_EQ(namedWith(m.bodies.front().named, key + "/EndCap"), 1);

    // The plane moves: the loft follows.
    m.feature(plane)->plane.distance = 60.0;
    doc::rebuild(m);
    EXPECT_NEAR(volumeOf(m.bodies.front()), 60.0 / 3.0 * (1600.0 + 400.0 + 800.0), 1e-3);
}

TEST(Loft, SquareToCircleAndThreeSections) {
    doc::PartModel m;
    const QUuid a = addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{-20, -20}, P2{20, 20}); });
    const QUuid p1 = addPlane(m, 40.0);
    const QUuid b = addSketch(m, 0, [](sketch::Sketch& s) { s.addCircle(0, 0, 12); }, p1);
    const QUuid id = addLoft(m, {a, b});
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    const auto stats = kernel::computeStats(m.bodies.front().shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_GT(stats.volume, 40.0 * kPi * 144.0); // more than the cylinder through the circle
    EXPECT_LT(stats.volume, 40.0 * 1600.0);      // less than the box through the square

    // A third section: smooth and flat sides make different solids.
    const QUuid p2 = addPlane(m, 80.0);
    const QUuid c = addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{-20, -20}, P2{20, 20}); }, p2);
    std::rotate(m.features.end() - 3, m.features.end() - 2, m.features.end()); // the loft last again
    ASSERT_EQ(m.features.back().id, id);
    m.feature(id)->loft.profiles = {a, b, c};
    doc::rebuild(m);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    const double smooth = volumeOf(m.bodies.front());
    m.feature(id)->loft.ruled = true;
    doc::rebuild(m);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    EXPECT_GT(std::abs(volumeOf(m.bodies.front()) - smooth), 1.0);
}

TEST(Loft, Errors) {
    doc::PartModel m;
    const QUuid a = addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{-20, -20}, P2{20, 20}); });
    const QUuid id = addLoft(m, {a});
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error); // one profile only

    // A profile with two contours.
    const QUuid p = addPlane(m, 30.0);
    const QUuid two = addSketch(m, 0,
                                [](sketch::Sketch& s) {
                                    s.addCircle(-10, 0, 3);
                                    s.addCircle(10, 0, 3);
                                },
                                p);
    std::rotate(m.features.end() - 3, m.features.end() - 2, m.features.end()); // the loft last again
    ASSERT_EQ(m.features.back().id, id);
    m.feature(id)->loft.profiles = {a, two};
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);
    EXPECT_TRUE(m.bodies.empty());

    // Two profiles in one plane: nothing between them (once a body of no volume).
    const QUuid circle = addSketch(m, 0, [](sketch::Sketch& s) { s.addCircle(0, 0, 5); });
    std::rotate(m.features.end() - 2, m.features.end() - 1, m.features.end());
    ASSERT_EQ(m.features.back().id, id);
    m.feature(id)->loft.profiles = {a, circle};
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);
    EXPECT_TRUE(m.feature(id)->message.contains(QStringLiteral("one plane"))) << m.feature(id)->message.toStdString();
    EXPECT_TRUE(m.bodies.empty());
}

TEST(SweepLoft, SaveAndLoad) {
    doc::PartModel m;
    const QUuid path = addSketch(m, 0, bentPath);
    const QUuid profile = addSketch(m, 1, [](sketch::Sketch& s) { s.addCircle(0, 0, 5); });
    const QUuid sweep = addSweep(m, profile, path);
    const QUuid a = addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{100, 0}, P2{140, 40}); });
    const QUuid plane = addPlane(m, 30.0);
    const QUuid b =
        addSketch(m, 0, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{110, 10}, P2{130, 30}); }, plane);
    const QUuid loft = addLoft(m, {a, b}, true);
    m.sweepCount = 1;
    m.loftCutCount = 4;
    ASSERT_EQ(m.feature(sweep)->state, doc::FeatureState::Ok) << m.feature(sweep)->message.toStdString();
    ASSERT_EQ(m.feature(loft)->state, doc::FeatureState::Ok) << m.feature(loft)->message.toStdString();
    ASSERT_EQ(m.bodies.size(), 2u);

    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath(QStringLiteral("sweep-loft.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, file, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    EXPECT_TRUE(loaded.model.feature(sweep)->sweep == m.feature(sweep)->sweep);
    EXPECT_TRUE(loaded.model.feature(loft)->loft == m.feature(loft)->loft);
    EXPECT_EQ(loaded.model.feature(sweep)->state, doc::FeatureState::Ok);
    EXPECT_EQ(loaded.model.feature(loft)->state, doc::FeatureState::Ok);
    EXPECT_EQ(loaded.model.sweepCount, 1);
    EXPECT_EQ(loaded.model.loftCutCount, 4);
    ASSERT_EQ(loaded.model.bodies.size(), 2u);
    EXPECT_NEAR(volumeOf(loaded.model.bodies[0]), volumeOf(m.bodies[0]), 1e-6);
    EXPECT_NEAR(volumeOf(loaded.model.bodies[1]), volumeOf(m.bodies[1]), 1e-6);
    // Both sketches of the sweep are its own.
    EXPECT_EQ(loaded.model.consumerOf(path)->id, sweep);
    EXPECT_EQ(loaded.model.consumerOf(profile)->id, sweep);
}
