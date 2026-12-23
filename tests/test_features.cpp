// Part features (Phase 3): sketch profiles, extrude / cut through the rebuild, persistent face
// references (ADR 0003) and native part files.

#include "doc/Document.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <GProp_GProps.hxx>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl;
using sketch::P2;

namespace {

constexpr double kPi = std::numbers::pi;

const gp_Ax3 kFront(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));

// A sketch plus its history entry at the end of the history.
doc::SketchFeature& addSketch(doc::PartModel& m, const gp_Ax3& plane, const QString& name) {
    doc::SketchFeature s;
    s.name = name;
    s.planeName = name;
    s.plane = plane;
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    m.sketches.push_back(std::move(s));
    return m.sketches.back();
}

QUuid addExtrude(doc::PartModel& m, const QUuid& sketch, double depth, bool cut = false,
                 doc::EndCondition end = doc::EndCondition::Blind, bool reverse = false) {
    doc::Feature f;
    f.type = doc::FeatureType::Extrude;
    f.name = cut ? QStringLiteral("ExtrudeCut%1").arg(++m.cutCount) : QStringLiteral("Extrude%1").arg(++m.extrudeCount);
    f.body = QUuid::createUuid();
    f.extrude.sketch = sketch;
    f.extrude.depth = depth;
    f.extrude.cut = cut;
    f.extrude.end = end;
    f.extrude.reverse = reverse;
    m.features.push_back(f);
    return f.id;
}

double volumeOf(const doc::PartModel& m) {
    double v = 0.0;
    for (const doc::Body& b : m.bodies) {
        v += kernel::computeStats(b.shape).volume;
    }
    return v;
}

// A sketch on the named face of the first body, like picking the face in the graphics area.
doc::SketchFeature& sketchOnFace(doc::PartModel& m, const QUuid& feature, const char* role, const QString& name) {
    const doc::Body& body = m.bodies.front();
    const std::vector<TopoDS_Face> faces = body.named.find(doc::namingKey(feature) + "/" + role);
    EXPECT_EQ(faces.size(), 1u);
    const gp_Pln plane = *kernel::planeOfFace(faces.front());
    doc::SketchFeature& s = addSketch(m, kernel::sketchAxesOnFace(plane), name);
    s.face = kernel::referenceTo(body.named, faces.front());
    return s;
}

} // namespace

TEST(Features, ProfileLeavesIslandsOut) {
    // Rectangle, a circle inside it and a smaller circle inside that: the even-odd rule extrudes
    // the rectangle minus the circle, plus the small disc.
    sketch::Sketch s;
    const auto rect = sketch::addRectangle(s, P2{0, 0}, P2{40, 30});
    const sketch::Id hole = s.addCircle(20, 15, 5);
    s.addCircle(20, 15, 2);
    const sketch::Contours contours = sketch::findRegions(s);
    ASSERT_EQ(contours.regions.size(), 3u);
    const std::vector<int> regions = kernel::defaultRegions(contours);
    ASSERT_EQ(regions.size(), 2u);

    std::string error;
    const kernel::Profile profile = kernel::buildProfile(s, kFront, contours, regions, &error);
    ASSERT_EQ(profile.faces.size(), 2u) << error;
    const kernel::NamedShape solid = kernel::extrude(profile, gp::DZ(), 10.0, "E", "S", &error);
    ASSERT_FALSE(solid.isNull()) << error;
    const kernel::ShapeStats stats = kernel::computeStats(solid.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.volume, (1200.0 - 25.0 * kPi + 4.0 * kPi) * 10.0, 1e-6);
    for (sketch::Id line : rect) {
        EXPECT_EQ(solid.find("E/Side(S:" + std::to_string(line) + ")").size(), 1u);
    }
    EXPECT_EQ(solid.find("E/Side(S:" + std::to_string(hole) + ")").size(), 1u);
    EXPECT_EQ(solid.find("E/StartCap").size(), 2u); // one per profile face, kept through the union
    EXPECT_EQ(solid.find("E/EndCap").size(), 2u);
}

TEST(Features, ProfileWithManyHoles) {
    // With many holes kept apart, the face is checked wire by wire (checking it whole is quadratic
    // in its holes). The face is the same, and valid when checked whole.
    auto sheet = [](int n) {
        sketch::Sketch s;
        sketch::addRectangle(s, P2{0, 0}, P2{10.0 * n, 10.0 * n});
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                s.addCircle(5.0 + 10.0 * i, 5.0 + 10.0 * j, 3.0);
            }
        }
        return s;
    };
    const sketch::Sketch s = sheet(8);
    const sketch::Contours contours = sketch::findRegions(s);
    const std::vector<int> regions = kernel::defaultRegions(contours);
    ASSERT_EQ(regions.size(), 1u);
    std::string error;
    const kernel::Profile profile = kernel::buildProfile(s, kFront, contours, regions, &error);
    ASSERT_EQ(profile.faces.size(), 1u) << error;
    EXPECT_TRUE(BRepCheck_Analyzer(profile.faces.front()).IsValid());
    GProp_GProps props;
    BRepGProp::SurfaceProperties(profile.faces.front(), props);
    EXPECT_NEAR(props.Mass(), 6400.0 - 64 * 9.0 * kPi, 1e-6);
    EXPECT_EQ(profile.edges.size(), 4u + 64u);
    const kernel::NamedShape solid = kernel::extrude(profile, gp::DZ(), 2.0, "E", "S", &error);
    ASSERT_FALSE(solid.isNull()) << error;
    EXPECT_TRUE(kernel::computeStats(solid.shape).valid);

    // Holes running the wrong way round are found wire by wire as when checked whole. A left-handed
    // plane (which sketches never have) turns them round: refused with few holes and with many.
    gp_Ax3 leftHanded = kFront;
    leftHanded.YReverse();
    for (const int n : {2, 8}) {
        const sketch::Sketch t = sheet(n);
        const sketch::Contours c = sketch::findRegions(t);
        EXPECT_TRUE(kernel::buildProfile(t, leftHanded, c, kernel::defaultRegions(c)).empty()) << n * n << " holes";
    }
}

TEST(Features, SketchOnFaceFollowsTheModel) {
    doc::PartModel m;
    doc::SketchFeature& base = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(base.sketch, P2{0, 0}, P2{40, 30});
    const QUuid baseId = base.id;
    const QUuid boss = addExtrude(m, baseId, 10.0);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(m), 12000.0, 1e-6);

    // Sketch2 on the top face, a circle cut through everything below it.
    doc::SketchFeature& top = sketchOnFace(m, boss, "EndCap", QStringLiteral("Sketch2"));
    EXPECT_NEAR(top.plane.Location().Z(), 10.0, 1e-9);
    top.sketch.addCircle(20, 15, 5);
    const QUuid topId = top.id;
    const QUuid hole = addExtrude(m, topId, 0.0, true, doc::EndCondition::ThroughAll, true);
    doc::PartModel before = m;
    doc::rebuild(m, &before);
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_EQ(m.feature(hole)->state, doc::FeatureState::Ok) << m.feature(hole)->message.toStdString();
    EXPECT_NEAR(volumeOf(m), 12000.0 - 25.0 * kPi * 10.0, 1e-6);

    // Make the boss taller: the sketch moves up with its face and the hole still goes through.
    doc::PartModel previous = m;
    m.feature(boss)->extrude.depth = 25.0;
    doc::rebuild(m, &previous);
    EXPECT_NEAR(m.sketch(topId)->plane.Location().Z(), 25.0, 1e-9);
    EXPECT_EQ(m.feature(topId)->state, doc::FeatureState::Ok);
    EXPECT_NEAR(volumeOf(m), 30000.0 - 25.0 * kPi * 25.0, 1e-6);

    // Widen the base sketch: the top face keeps its name.
    previous = m;
    for (sketch::Point& p : m.sketch(baseId)->sketch.points()) {
        if (std::abs(p.x - 40.0) < 1e-9) { // the right side and the corners joined to it
            p.x = 60.0;
        }
    }
    doc::rebuild(m, &previous);
    EXPECT_EQ(m.feature(topId)->state, doc::FeatureState::Ok);
    EXPECT_NEAR(volumeOf(m), 60.0 * 30.0 * 25.0 - 25.0 * kPi * 25.0, 1e-6);
}

TEST(Features, MissingFaceIsReportedNotGuessed) {
    doc::PartModel m;
    doc::SketchFeature& base = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(base.sketch, P2{0, 0}, P2{40, 30});
    addExtrude(m, base.id, 10.0);
    doc::rebuild(m);
    doc::SketchFeature& block = sketchOnFace(m, m.features[1].id, "EndCap", QStringLiteral("Sketch2"));
    sketch::addRectangle(block.sketch, P2{5, 5}, P2{15, 15});
    const QUuid upper = addExtrude(m, block.id, 10.0);
    doc::rebuild(m);
    doc::SketchFeature& onUpper = sketchOnFace(m, upper, "EndCap", QStringLiteral("Sketch3"));
    onUpper.sketch.addCircle(10, 10, 2);
    const QUuid onUpperId = onUpper.id;
    const QUuid cut = addExtrude(m, onUpperId, 3.0, true, doc::EndCondition::Blind, true);
    doc::rebuild(m);
    EXPECT_EQ(m.feature(cut)->state, doc::FeatureState::Ok);
    EXPECT_NEAR(volumeOf(m), 12000.0 + 1000.0 - 4.0 * kPi * 3.0, 1e-6);

    // Suppressing the upper block takes away the face Sketch3 is on: an error, not a guess.
    doc::PartModel previous = m;
    m.feature(upper)->suppressed = true;
    doc::rebuild(m, &previous);
    EXPECT_EQ(m.feature(upper)->state, doc::FeatureState::Suppressed);
    EXPECT_EQ(m.feature(onUpperId)->state, doc::FeatureState::Error);
    EXPECT_EQ(m.feature(cut)->state, doc::FeatureState::Error);
    EXPECT_NEAR(volumeOf(m), 12000.0, 1e-6);

    previous = m;
    m.feature(upper)->suppressed = false;
    doc::rebuild(m, &previous);
    EXPECT_EQ(m.feature(onUpperId)->state, doc::FeatureState::Ok);
    EXPECT_EQ(m.feature(cut)->state, doc::FeatureState::Ok);
}

TEST(Features, BossesMergeOnlyWhenTheyTouch) {
    doc::PartModel m;
    doc::SketchFeature& a = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(a.sketch, P2{0, 0}, P2{10, 10});
    addExtrude(m, a.id, 5.0);
    doc::SketchFeature& b = addSketch(m, kFront, QStringLiteral("Sketch2"));
    sketch::addRectangle(b.sketch, P2{30, 0}, P2{40, 10});
    addExtrude(m, b.id, 5.0);
    doc::rebuild(m);
    EXPECT_EQ(m.bodies.size(), 2u); // apart: two bodies

    doc::SketchFeature& bridge = addSketch(m, kFront, QStringLiteral("Sketch3"));
    sketch::addRectangle(bridge.sketch, P2{10, 0}, P2{30, 5});
    const QUuid join = addExtrude(m, bridge.id, 5.0);
    doc::PartModel previous = m;
    doc::rebuild(m, &previous);
    ASSERT_EQ(m.bodies.size(), 1u); // the bridge joins both
    EXPECT_NEAR(volumeOf(m), (100.0 + 100.0 + 100.0) * 5.0, 1e-6);
    EXPECT_TRUE(kernel::computeStats(m.bodies.front().shape).valid);

    previous = m;
    m.feature(join)->extrude.merge = false;
    doc::rebuild(m, &previous);
    EXPECT_EQ(m.bodies.size(), 3u);
}

TEST(Features, RebuildReusesUnchangedResults) {
    doc::PartModel m;
    doc::SketchFeature& a = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(a.sketch, P2{0, 0}, P2{10, 10});
    addExtrude(m, a.id, 5.0);
    doc::SketchFeature& b = addSketch(m, kFront, QStringLiteral("Sketch2"));
    b.sketch.addCircle(5, 5, 2);
    const QUuid cut = addExtrude(m, b.id, 0.0, true, doc::EndCondition::ThroughAll);
    doc::rebuild(m);
    const doc::PartModel previous = m;
    m.feature(cut)->extrude.end = doc::EndCondition::Blind;
    m.feature(cut)->extrude.depth = 2.0;
    doc::rebuild(m, &previous);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(m.features[static_cast<size_t>(i)].after, previous.features[static_cast<size_t>(i)].after);
    }
    EXPECT_NE(m.features[3].after, previous.features[3].after);
    EXPECT_NEAR(volumeOf(m), 500.0 - 4.0 * kPi * 2.0, 1e-6);
}

TEST(Features, DocumentRebuildsOnEveryEditAndUndoes) {
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"));
    QUuid sketchId, boss;
    ASSERT_TRUE(d.transact(QStringLiteral("Extrude"), [&](doc::PartModel& m) {
        doc::SketchFeature& s = addSketch(m, kFront, QStringLiteral("Sketch1"));
        sketch::addRectangle(s.sketch, P2{0, 0}, P2{10, 10});
        sketchId = s.id;
        boss = addExtrude(m, sketchId, 5.0);
        return true;
    }));
    EXPECT_NEAR(volumeOf(d.model()), 500.0, 1e-6);
    ASSERT_TRUE(d.transact(QStringLiteral("Edit"), [&](doc::PartModel& m) {
        m.feature(boss)->extrude.depth = 7.0;
        return true;
    }));
    EXPECT_NEAR(volumeOf(d.model()), 700.0, 1e-6);
    d.undo();
    EXPECT_NEAR(volumeOf(d.model()), 500.0, 1e-6);
}

TEST(PartFile, SaveAndOpenRoundTrip) {
    doc::PartModel m;
    doc::addImport(m, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, -20), 10, 10, 20).Shape(), QStringLiteral("Block"),
                   QStringLiteral("C:/models/block.step"));
    doc::SketchFeature& s = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(s.sketch, P2{0, 0}, P2{10, 10});
    s.sketch.addDimension(sketch::ConstraintType::Distance, {s.sketch.curves().front().id}, 10.0);
    const QUuid sketchId = s.id;
    addExtrude(m, sketchId, 5.0);
    m.units.system = UnitSystem::Inch;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u); // the boss merged into the imported block
    m.bodies.front().name = QStringLiteral("Bracket");
    m.bodies.front().color = QColor(200, 30, 40);

    const QString path = QDir::current().absoluteFilePath(QStringLiteral("test_roundtrip.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, path, &error)) << error.toStdString();
    ASSERT_TRUE(doc::savePart(m, path, &error)) << error.toStdString(); // again: keeps a .bak
    EXPECT_TRUE(QFile::exists(path + QStringLiteral(".bak")));

    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const doc::PartModel& r = loaded.model;
    EXPECT_EQ(r.features.size(), m.features.size());
    EXPECT_EQ(r.units.system, UnitSystem::Inch);
    EXPECT_EQ(r.extrudeCount, m.extrudeCount);
    ASSERT_NE(r.sketch(sketchId), nullptr);
    EXPECT_TRUE(r.sketch(sketchId)->sketch == m.sketch(sketchId)->sketch);
    ASSERT_EQ(r.bodies.size(), 1u);
    EXPECT_EQ(r.bodies.front().id, m.bodies.front().id);
    EXPECT_EQ(r.bodies.front().name, QStringLiteral("Bracket"));
    EXPECT_EQ(r.bodies.front().color, QColor(200, 30, 40));
    EXPECT_NEAR(volumeOf(r), volumeOf(m), 1e-6);
    EXPECT_NEAR(volumeOf(r), 2000.0 + 500.0, 1e-6);

    QFile::remove(path);
    QFile::remove(path + QStringLiteral(".bak"));
    EXPECT_FALSE(doc::loadPart(path).ok);
}

namespace {

// A 40 x 30 x 10 block (z 0..10) and a sketch on its top face holding a 10 x 10 square at
// (x0, y0); the square's extrude is returned in `boss` (Blind 5, merged).
struct BlockWithSquare {
    doc::PartModel m;
    QUuid block, square, boss;

    BlockWithSquare(double x0, double y0) {
        doc::SketchFeature& base = addSketch(m, kFront, QStringLiteral("Sketch1"));
        sketch::addRectangle(base.sketch, P2{0, 0}, P2{40, 30});
        block = addExtrude(m, base.id, 10.0);
        doc::rebuild(m);
        doc::SketchFeature& top = sketchOnFace(m, block, "EndCap", QStringLiteral("Sketch2"));
        sketch::addRectangle(top.sketch, P2{x0, y0}, P2{x0 + 10, y0 + 10});
        square = top.id;
        boss = addExtrude(m, square, 5.0);
    }
    doc::Feature& extrude() { return *m.feature(boss); }
    QUuid addPoint(double x, double y, double z) {
        doc::Feature f;
        f.type = doc::FeatureType::Point;
        f.name = QStringLiteral("Point%1").arg(++m.pointCount);
        f.point.x = x;
        f.point.y = y;
        f.point.z = z;
        m.features.insert(m.features.begin() + 1, f); // before the sketches, so everything can use it
        return f.id;
    }
};

} // namespace

TEST(Features, ExtrudeUpToAPoint) {
    BlockWithSquare b(5, 5);
    const QUuid point = b.addPoint(0, 0, 25);
    b.extrude().extrude.end = doc::EndCondition::UpToVertex;
    b.extrude().extrude.upToPoint.feature = point;
    doc::rebuild(b.m);
    ASSERT_EQ(b.extrude().state, doc::FeatureState::Ok) << b.extrude().message.toStdString();
    EXPECT_NEAR(volumeOf(b.m), 12000.0 + 100.0 * 15.0, 1e-6);

    b.m.feature(point)->point.z = 35.0;
    doc::rebuild(b.m);
    EXPECT_NEAR(volumeOf(b.m), 12000.0 + 100.0 * 25.0, 1e-6);

    // A point below the sketch: refused, unless reversed (then it cuts nothing new: a boss into
    // the block it stands on adds nothing).
    b.m.feature(point)->point.z = 4.0;
    doc::rebuild(b.m);
    EXPECT_EQ(b.extrude().state, doc::FeatureState::Error);
    b.extrude().extrude.reverse = true;
    doc::rebuild(b.m);
    EXPECT_EQ(b.extrude().state, doc::FeatureState::Warning);
    EXPECT_TRUE(b.extrude().message.contains(QStringLiteral("changes nothing"))) << b.extrude().message.toStdString();
    EXPECT_NEAR(volumeOf(b.m), 12000.0, 1e-6);
}

TEST(Features, ExtrudeUpToASurface) {
    BlockWithSquare b(20, 5);
    // A plane rising with y: z = 30 + y, through three points.
    const QUuid p1 = b.addPoint(0, 0, 30), p2 = b.addPoint(40, 0, 30), p3 = b.addPoint(0, 30, 60);
    doc::Feature plane;
    plane.type = doc::FeatureType::Plane;
    plane.name = QStringLiteral("Plane1");
    plane.plane.kind = doc::PlaneKind::ThreePoints;
    plane.plane.point1.feature = p1;
    plane.plane.point2.feature = p2;
    plane.plane.point3.feature = p3;
    b.m.features.insert(b.m.features.begin() + 4, plane);
    b.extrude().extrude.end = doc::EndCondition::UpToSurface;
    b.extrude().extrude.upToPlane.feature = plane.id;
    doc::rebuild(b.m);
    ASSERT_EQ(b.extrude().state, doc::FeatureState::Ok) << b.extrude().message.toStdString();
    // Over x 20..30, y 5..15 the boss rises from z = 10 to z = 30 + y.
    EXPECT_NEAR(volumeOf(b.m), 12000.0 + 10.0 * (20.0 * 10.0 + (15.0 * 15.0 - 5.0 * 5.0) / 2.0), 1e-6);
    ASSERT_EQ(b.m.bodies.size(), 1u);
    EXPECT_EQ(b.m.bodies.front().named.find(doc::namingKey(b.boss) + "/EndCap").size(), 1u);
    EXPECT_TRUE(kernel::computeStats(b.m.bodies.front().shape).valid);

    // A parallel plane is a plain depth; one the extrude runs along never stops it.
    b.m.feature(plane.id)->plane = doc::PlaneParams{};
    b.m.feature(plane.id)->plane.distance = 22.0; // the Front plane moved up
    doc::rebuild(b.m);
    ASSERT_EQ(b.extrude().state, doc::FeatureState::Ok) << b.extrude().message.toStdString();
    EXPECT_NEAR(volumeOf(b.m), 12000.0 + 100.0 * 12.0, 1e-6);
    b.m.feature(plane.id)->plane.base.standard = 1; // the Top plane: y = 22, along the extrude
    doc::rebuild(b.m);
    EXPECT_EQ(b.extrude().state, doc::FeatureState::Error);

    // Up to a face of the model: the block's bottom, reversed, cuts the square right through.
    b.extrude().extrude.cut = true;
    b.extrude().extrude.reverse = true;
    const kernel::NamedShape& block = b.m.feature(b.block)->after->bodies.front().shape;
    b.extrude().extrude.upToFace =
        kernel::referenceTo(block, block.find(doc::namingKey(b.block) + "/StartCap").front());
    doc::rebuild(b.m);
    ASSERT_EQ(b.extrude().state, doc::FeatureState::Ok) << b.extrude().message.toStdString();
    EXPECT_NEAR(volumeOf(b.m), 12000.0 - 100.0 * 10.0, 1e-6);
}

TEST(Features, TrimByACurvedFace) {
    // A 10 x 10 square on the Front plane extruded up to a cylinder of radius 20 lying along X at
    // z = 50: it stops on the near side of the cylinder.
    sketch::Sketch s;
    sketch::addRectangle(s, P2{-5, -5}, P2{5, 5});
    const sketch::Contours contours = sketch::findRegions(s);
    const kernel::Profile profile = kernel::buildProfile(s, kFront, contours, kernel::defaultRegions(contours));
    std::string error;
    const kernel::NamedShape prism = kernel::extrude(profile, gp::DZ(), 200.0, "E", "S", &error);
    ASSERT_FALSE(prism.isNull()) << error;
    const TopoDS_Shape cylinder =
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-30, 0, 50), gp::DX()), 20.0, 60.0).Shape();
    TopoDS_Face round;
    for (TopExp_Explorer it(cylinder, TopAbs_FACE); it.More(); it.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(it.Current())).GetType() == GeomAbs_Cylinder) {
            round = TopoDS::Face(it.Current());
        }
    }
    const kernel::NamedShape trimmed = kernel::trimByFace(prism, round, "E", &error);
    ASSERT_FALSE(trimmed.isNull()) << error;
    // The volume under z = 50 - sqrt(400 - y^2) over the square.
    const double underArc = 5.0 * std::sqrt(375.0) + 400.0 * std::asin(0.25);
    GProp_GProps props;
    BRepGProp::VolumeProperties(trimmed.shape, props);
    EXPECT_NEAR(props.Mass(), 10.0 * (500.0 - underArc), 1e-6);
    EXPECT_GE(trimmed.find("E/EndCap").size(), 1u);
    EXPECT_EQ(trimmed.find("E/StartCap").size(), 1u);

    // A small ball cannot stop the whole square.
    const TopoDS_Shape ball = BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 50), 2.0).Shape();
    TopExp_Explorer face(ball, TopAbs_FACE);
    EXPECT_TRUE(kernel::trimByFace(prism, TopoDS::Face(face.Current()), "E", &error).isNull());
    EXPECT_NE(error.find("right across"), std::string::npos) << error;
}

TEST(Features, ExtrudeWithADraft) {
    doc::PartModel m;
    doc::SketchFeature& base = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(base.sketch, P2{0, 0}, P2{40, 30});
    base.sketch.addCircle(20, 15, 5);
    const QUuid boss = addExtrude(m, base.id, 10.0);
    m.feature(boss)->extrude.draft = 5.0;
    doc::rebuild(m);
    ASSERT_EQ(m.feature(boss)->state, doc::FeatureState::Ok) << m.feature(boss)->message.toStdString();
    // The outside narrows and the hole widens going up, both by tan 5 degrees a side.
    const double t = std::tan(5.0 * kPi / 180.0), h = 10.0;
    const double a2 = 40.0 - 2 * h * t, b2 = 30.0 - 2 * h * t, r2 = 5.0 + h * t;
    const double outside = h / 6.0 * (40.0 * 30.0 + 4.0 * (40.0 + a2) / 2.0 * (30.0 + b2) / 2.0 + a2 * b2);
    const double hole = kPi * h / 3.0 * (25.0 + 5.0 * r2 + r2 * r2);
    EXPECT_NEAR(volumeOf(m), outside - hole, 1e-6);
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_EQ(m.bodies.front().named.find(doc::namingKey(boss) + "/EndCap").size(), 1u);
    int sides = 0;
    for (const auto& [face, name] : m.bodies.front().named.faces) {
        sides += name.find("/Side(") != std::string::npos ? 1 : 0;
    }
    EXPECT_EQ(sides, 5);

    // Driven by an equation, outwards; and too steep.
    m.equations.push_back({QStringLiteral("Extrude1.Draft"), QStringLiteral("-3deg")});
    doc::rebuild(m);
    EXPECT_EQ(m.feature(boss)->state, doc::FeatureState::Ok) << m.feature(boss)->message.toStdString();
    EXPECT_GT(volumeOf(m), 40.0 * 30.0 * 10.0 - kPi * 25.0 * 10.0);
    m.equations.front().expression = QStringLiteral("89.5deg");
    doc::rebuild(m);
    EXPECT_EQ(m.feature(boss)->state, doc::FeatureState::Error);
}

TEST(Features, FlipSideToCut) {
    // A 40 x 30 x 10 block; a 10 x 10 square cut from its bottom face up.
    doc::PartModel m;
    doc::SketchFeature& base = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(base.sketch, P2{0, 0}, P2{40, 30});
    addExtrude(m, base.id, 10.0);
    doc::SketchFeature& square = addSketch(m, kFront, QStringLiteral("Sketch2"));
    sketch::addRectangle(square.sketch, P2{10, 10}, P2{20, 20});
    const QUuid cut = addExtrude(m, square.id, 4.0, true);
    doc::rebuild(m);
    ASSERT_EQ(m.feature(cut)->state, doc::FeatureState::Ok) << m.feature(cut)->message.toStdString();
    EXPECT_NEAR(volumeOf(m), 12000.0 - 400.0, 1e-6);

    // Flipped: everything round the square goes, 4 deep; the square stands as a post.
    m.feature(cut)->extrude.flipSide = true;
    doc::rebuild(m);
    ASSERT_EQ(m.feature(cut)->state, doc::FeatureState::Ok) << m.feature(cut)->message.toStdString();
    EXPECT_NEAR(volumeOf(m), 12000.0 - (1200.0 - 100.0) * 4.0, 1e-6);
    ASSERT_EQ(m.bodies.size(), 1u);
    const std::string key = doc::namingKey(cut);
    EXPECT_EQ(m.bodies.front().named.find(key + "/EndCap").size(), 1u); // the floor round the post
    EXPECT_EQ(m.bodies.front().named.find(key + "/Outside").size(), 0u);
    int walls = 0;
    for (const auto& [face, name] : m.bodies.front().named.faces) {
        walls += name.compare(0, key.size() + 6, key + "/Side(") == 0 ? 1 : 0;
    }
    EXPECT_EQ(walls, 4); // the post's sides

    // Through all: only the post is left.
    m.feature(cut)->extrude.end = doc::EndCondition::ThroughAll;
    doc::rebuild(m);
    ASSERT_EQ(m.feature(cut)->state, doc::FeatureState::Ok) << m.feature(cut)->message.toStdString();
    EXPECT_NEAR(volumeOf(m), 1000.0, 1e-6);

    // With a draft the post tapers going up.
    m.feature(cut)->extrude.end = doc::EndCondition::Blind;
    m.feature(cut)->extrude.draft = 5.0;
    doc::rebuild(m);
    ASSERT_EQ(m.feature(cut)->state, doc::FeatureState::Ok) << m.feature(cut)->message.toStdString();
    const double t = std::tan(5.0 * kPi / 180.0), top = 10.0 - 2.0 * 4.0 * t;
    const double post = 4.0 / 3.0 * (100.0 + 10.0 * top + top * top);
    EXPECT_NEAR(volumeOf(m), 12000.0 - (1200.0 * 4.0 - post), 1e-6);

    // Saved and opened again.
    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("flip.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_TRUE(loaded.model.feature(cut)->extrude == m.feature(cut)->extrude);
}

TEST(Features, RevolveAboutAnAxisOutsideTheSketch) {
    // A 40 x 30 x 10 block, and a 10 x 5 rectangle on the Front plane to its right.
    doc::PartModel m;
    doc::SketchFeature& base = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(base.sketch, P2{0, 0}, P2{40, 30});
    addExtrude(m, base.id, 10.0);
    doc::SketchFeature& profile = addSketch(m, kFront, QStringLiteral("Sketch2"));
    sketch::addRectangle(profile.sketch, P2{50, 0}, P2{60, 5});
    const QUuid profileId = profile.id;
    doc::Feature revolve;
    revolve.type = doc::FeatureType::Revolve;
    revolve.name = QStringLiteral("Revolve1");
    revolve.body = QUuid::createUuid();
    revolve.revolve.sketch = profileId;
    revolve.revolve.merge = false;
    const QUuid id = revolve.id;
    m.features.push_back(revolve);
    const auto ringVolume = [&] {
        for (const doc::Body& b : m.bodies) {
            if (b.feature == id) {
                return kernel::computeStats(b.shape).volume;
            }
        }
        return 0.0;
    };

    // No centreline and no axis: a clear error.
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);

    // The default Y axis lies in the sketch: a ring from radius 50 to 60, 5 high.
    doc::AxisRef y;
    y.standard = 1;
    m.feature(id)->revolve.axisRef = y;
    doc::rebuild(m);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    EXPECT_NEAR(ringVolume(), kPi * (3600.0 - 2500.0) * 5.0, 1e-6);

    // The Z axis is square to the sketch.
    doc::AxisRef z;
    z.standard = 2;
    m.feature(id)->revolve.axisRef = z;
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);

    // The block's edges along Y at x = 40: on the sketch plane, then 10 above it.
    const auto edgeAt = [&](double zLevel) {
        doc::AxisRef r;
        for (TopExp_Explorer it(m.bodies.front().shape, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge edge = TopoDS::Edge(it.Current());
            BRepAdaptor_Curve c(edge);
            const gp_Pnt a = c.Value(c.FirstParameter()), b = c.Value(c.LastParameter());
            if (std::abs(a.X() - 40) < 1e-9 && std::abs(b.X() - 40) < 1e-9 && std::abs(a.Z() - zLevel) < 1e-9 &&
                std::abs(b.Z() - zLevel) < 1e-9) {
                r.edge = kernel::edgeReferenceTo(m.bodies.front().named, edge);
            }
        }
        return r;
    };
    m.feature(id)->revolve.axisRef = edgeAt(0.0);
    ASSERT_TRUE(m.feature(id)->revolve.axisRef->edge);
    doc::rebuild(m);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    EXPECT_NEAR(ringVolume(), kPi * (400.0 - 100.0) * 5.0, 1e-6);

    // Off the plane, 10 above it: the profile reaches from sqrt(10^2 + 10^2) to sqrt(20^2 + 10^2)
    // from the edge, so the ring is 5 long between those radii.
    m.feature(id)->revolve.axisRef = edgeAt(10.0);
    ASSERT_TRUE(m.feature(id)->revolve.axisRef->edge);
    doc::rebuild(m);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    EXPECT_NEAR(ringVolume(), kPi * (500.0 - 200.0) * 5.0, 1e-6);

    // Through the profile: a line crossing the rectangle.
    doc::SketchFeature* sk = m.sketch(profileId);
    sk->sketch.curve(sk->sketch.addLine(55, -10, 55, 20))->construction = true;
    m.feature(id)->revolve.axisRef.reset();
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);

    // Saved and opened again with the picked edge.
    m.feature(id)->revolve.axisRef = edgeAt(10.0);
    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("revolve-axis.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_TRUE(loaded.model.feature(id)->revolve == m.feature(id)->revolve);
}

TEST(PartFile, AppearancesAndPropertiesSurviveRebuildsAndFiles) {
    doc::PartModel m;
    doc::SketchFeature& base = addSketch(m, kFront, QStringLiteral("Sketch1"));
    sketch::addRectangle(base.sketch, P2{0, 0}, P2{40, 30});
    const QUuid boss = addExtrude(m, base.id, 10.0);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    m.color = QColor(0x2E78C1);
    m.properties = {{QStringLiteral("Part Number"), QStringLiteral("BL-0042")},
                    {QStringLiteral("Description"), QStringLiteral("Bracket, Ø 6 holes")}};
    doc::Body& body = m.bodies.front();
    body.color = QColor(0xC0392B);
    const TopoDS_Face top = body.named.find(doc::namingKey(boss) + "/EndCap").front();
    body.faceColors.emplace_back(kernel::referenceTo(body.named, top), QColor(0x2E9E5B));

    // A change upstream: the face keeps its colour (found again by name).
    m.feature(boss)->extrude.depth = 25.0;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    ASSERT_EQ(m.bodies.front().faceColors.size(), 1u);
    const kernel::Resolved r = kernel::resolve({&m.bodies.front().named}, m.bodies.front().faceColors.front().first);
    ASSERT_NE(r.status, kernel::RefStatus::Missing);
    EXPECT_NEAR(BRepAdaptor_Surface(r.face).Plane().Location().Z(), 25.0, 1e-9);

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("appearance.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    EXPECT_EQ(loaded.model.color, m.color);
    EXPECT_EQ(loaded.model.properties, m.properties);
    ASSERT_EQ(loaded.model.bodies.size(), 1u);
    EXPECT_EQ(loaded.model.bodies.front().color, m.bodies.front().color);
    EXPECT_EQ(loaded.model.bodies.front().faceColors, m.bodies.front().faceColors);
}

TEST(PartFile, ExtrudeEndConditionsAndDraftRoundTrip) {
    BlockWithSquare b(5, 5);
    const QUuid point = b.addPoint(1, 2, 30);
    doc::ExtrudeParams& p = b.extrude().extrude;
    p.end = doc::EndCondition::UpToVertex;
    p.upToPoint.feature = point;
    p.draft = 2.5;
    doc::rebuild(b.m);
    ASSERT_EQ(b.extrude().state, doc::FeatureState::Ok) << b.extrude().message.toStdString();
    doc::Feature surface = b.extrude();
    surface.id = QUuid::createUuid();
    surface.extrude.end = doc::EndCondition::UpToSurface;
    surface.extrude.upToPlane.feature = point; // any id: only saved here
    surface.extrude.upToFace = kernel::FaceRef{"a/EndCap", {}};
    surface.extrude.upToPoint = {}; // only the references the end condition uses are saved
    b.m.features.push_back(surface);

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("ends.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(b.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_TRUE(loaded.model.feature(b.boss)->extrude == b.extrude().extrude);
    EXPECT_TRUE(loaded.model.feature(surface.id)->extrude == surface.extrude);
}
