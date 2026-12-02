// Mirror: the kernel image, merging into the original or making new bodies, following upstream
// edits, and saving.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepBndLib.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <functional>
#include <numbers>

using namespace bl;
using sketch::P2;

namespace {

int namedWith(const kernel::NamedShape& shape, const std::string& prefix) {
    int n = 0;
    for (const auto& [face, name] : shape.faces) {
        n += name.rfind(prefix, 0) == 0 ? 1 : 0;
    }
    return n;
}

Bnd_Box boundsOf(const TopoDS_Shape& s) {
    Bnd_Box box;
    BRepBndLib::Add(s, box);
    box.SetGap(0.0);
    return box;
}

// A 40 x 30 x `depth` block extruded from the Front plane, then a mirror of it about `plane`.
struct Part {
    doc::PartModel m;
    QUuid boss, mirror;
};
Part makeMirroredBlock(double depth, const doc::PlaneRef& plane, bool merge = true) {
    Part p;
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch1");
    s.plane = doc::standardPlane(0);
    sketch::addRectangle(s.sketch, P2{0, 0}, P2{40, 30});
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    p.m.features.push_back(entry);
    p.m.sketches.push_back(std::move(s));

    doc::Feature boss;
    boss.type = doc::FeatureType::Extrude;
    boss.name = QStringLiteral("Extrude1");
    boss.body = QUuid::createUuid();
    boss.extrude.sketch = entry.id;
    boss.extrude.depth = depth;
    p.boss = boss.id;
    p.m.features.push_back(boss);

    doc::Feature mirror;
    mirror.type = doc::FeatureType::Mirror;
    mirror.name = QStringLiteral("Mirror1");
    mirror.mirror.plane = plane;
    mirror.mirror.merge = merge;
    p.mirror = mirror.id;
    p.m.features.push_back(mirror);
    doc::rebuild(p.m);
    return p;
}

// The end cap of the block (z = depth) as a plane reference.
doc::PlaneRef endCapOf(const QUuid& boss) {
    doc::PlaneRef r;
    kernel::FaceRef face;
    face.name = doc::namingKey(boss) + "/EndCap";
    r.face = face;
    return r;
}

double volumeOf(const doc::Body& b) { return kernel::computeStats(b.shape).volume; }

} // namespace

TEST(Mirror, KernelImage) {
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), "Box");
    std::string error;
    const kernel::NamedShape r = kernel::mirrored(box, gp_Ax2(gp_Pnt(50, 0, 0), gp_Dir(1, 0, 0)), "M", &error);
    ASSERT_FALSE(r.isNull()) << error;
    const auto stats = kernel::computeStats(r.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.volume, 8000.0, 1e-6);
    double x0, y0, z0, x1, y1, z1;
    boundsOf(r.shape).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(x0, 60.0, 1e-6);
    EXPECT_NEAR(x1, 100.0, 1e-6);
    EXPECT_EQ(namedWith(r, "M/Mirror(Box/"), 6);
}

TEST(Mirror, MergesAboutAFaceOfTheBody) {
    Part p = makeMirroredBlock(10.0, {});
    // Mirrored about its own end cap: twice as deep, one body.
    p.m.feature(p.mirror)->mirror.plane = endCapOf(p.boss);
    doc::rebuild(p.m);
    const doc::Feature* mirror = p.m.feature(p.mirror);
    ASSERT_EQ(mirror->state, doc::FeatureState::Ok) << mirror->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 40.0 * 30.0 * 20.0, 1e-6);
    double x0, y0, z0, x1, y1, z1;
    boundsOf(p.m.bodies.front().shape).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z1, 20.0, 1e-6);

    // A deeper block: the mirror follows its end cap.
    p.m.feature(p.boss)->extrude.depth = 15.0;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.mirror)->state, doc::FeatureState::Ok);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 40.0 * 30.0 * 30.0, 1e-6);
}

TEST(Mirror, ImageApartIsABodyOfItsOwn) {
    // About a plane 5 mm behind the Front plane: the image is 10 mm away from the block.
    doc::PartModel m;
    doc::Feature plane;
    plane.type = doc::FeatureType::Plane;
    plane.name = QStringLiteral("Plane1");
    plane.plane.distance = 5.0;
    plane.plane.flip = true;
    doc::PlaneRef onPlane;
    onPlane.feature = plane.id;

    Part p = makeMirroredBlock(10.0, onPlane);
    p.m.features.insert(p.m.features.begin(), plane);
    doc::rebuild(p.m);
    const doc::Feature* mirror = p.m.feature(p.mirror);
    EXPECT_EQ(mirror->state, doc::FeatureState::Warning) << mirror->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 2u);
    double x0, y0, z0, x1, y1, z1;
    boundsOf(p.m.bodies[1].shape).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z0, -20.0, 1e-6);
    EXPECT_NEAR(z1, -10.0, 1e-6);

    // The copy keeps its id (and so its name and colour) from one rebuild to the next.
    const QUuid copy = p.m.bodies[1].id;
    p.m.feature(p.boss)->extrude.depth = 12.0;
    doc::rebuild(p.m);
    ASSERT_EQ(p.m.bodies.size(), 2u);
    EXPECT_EQ(p.m.bodies[1].id, copy);
}

TEST(Mirror, WithoutMergingTouchingImagesStayApart) {
    Part p = makeMirroredBlock(10.0, {}, false); // about the Front plane, touching at z = 0
    EXPECT_EQ(p.m.feature(p.mirror)->state, doc::FeatureState::Ok);
    ASSERT_EQ(p.m.bodies.size(), 2u);
    EXPECT_NEAR(volumeOf(p.m.bodies[1]), 40.0 * 30.0 * 10.0, 1e-6);
}

TEST(Mirror, OnlyThePickedBodies) {
    Part p = makeMirroredBlock(10.0, {}, false);
    p.m.feature(p.mirror)->mirror.bodies = {QUuid::createUuid()}; // a body that is not there
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.mirror)->state, doc::FeatureState::Error);
    EXPECT_EQ(p.m.bodies.size(), 1u);
    p.m.feature(p.mirror)->mirror.bodies = {p.m.bodies.front().id};
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.bodies.size(), 2u);
}

TEST(Mirror, SavesAndLoads) {
    Part p = makeMirroredBlock(10.0, {}, true);
    p.m.feature(p.mirror)->mirror.plane = endCapOf(p.boss);
    p.m.feature(p.mirror)->mirror.bodies = {p.m.features[1].body};
    p.m.mirrorCount = 1;
    doc::rebuild(p.m);
    const double volume = volumeOf(p.m.bodies.front());

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("mirror.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(p.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const doc::Feature* mirror = loaded.model.feature(p.mirror);
    ASSERT_NE(mirror, nullptr);
    EXPECT_EQ(mirror->type, doc::FeatureType::Mirror);
    EXPECT_TRUE(mirror->mirror == p.m.feature(p.mirror)->mirror);
    EXPECT_EQ(mirror->state, doc::FeatureState::Ok);
    EXPECT_EQ(loaded.model.mirrorCount, 1);
    ASSERT_EQ(loaded.model.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(loaded.model.bodies.front()), volume, 1e-6);
}

namespace {

// A 40 x 30 x 10 block centred on the Right plane (x = -20 to 20), a hole cut through it at
// x = 10 and a 5 x 5 x 5 boss on its top at x = 5 to 10, then a mirror (of nothing yet) about the
// Right plane.
struct Features {
    doc::PartModel m;
    QUuid block, cut, boss, mirror;
};
QUuid addSketch(doc::PartModel& m, const gp_Ax3& plane, const std::function<void(sketch::Sketch&)>& draw) {
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch");
    s.plane = plane;
    draw(s.sketch);
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    m.sketches.push_back(std::move(s));
    return entry.id;
}
QUuid addExtrude(doc::PartModel& m, const QUuid& sketch, double depth, bool cut, const QString& name) {
    doc::Feature f;
    f.type = doc::FeatureType::Extrude;
    f.name = name;
    f.body = QUuid::createUuid();
    f.extrude.sketch = sketch;
    f.extrude.depth = depth;
    f.extrude.cut = cut;
    m.features.push_back(f);
    return f.id;
}
Features makeFeatures() {
    Features p;
    const QUuid base = addSketch(p.m, doc::standardPlane(0), [](sketch::Sketch& s) {
        sketch::addRectangle(s, P2{-20, 0}, P2{20, 30});
    });
    p.block = addExtrude(p.m, base, 10.0, false, QStringLiteral("Extrude1"));
    // The hole: drawn on the top, cut down through the block.
    const gp_Ax3 top(gp_Pnt(0, 0, 10), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    const QUuid circle = addSketch(p.m, top, [](sketch::Sketch& s) { s.addCircle(10, 15, 3); });
    p.cut = addExtrude(p.m, circle, 10.0, true, QStringLiteral("Cut1"));
    p.m.feature(p.cut)->extrude.reverse = true;
    const QUuid square = addSketch(p.m, top, [](sketch::Sketch& s) {
        sketch::addRectangle(s, P2{5, 5}, P2{10, 10});
    });
    p.boss = addExtrude(p.m, square, 5.0, false, QStringLiteral("Boss1"));
    doc::Feature mirror;
    mirror.type = doc::FeatureType::Mirror;
    mirror.name = QStringLiteral("Mirror1");
    mirror.mirror.plane.standard = 2; // Right: x = 0
    p.mirror = mirror.id;
    p.m.features.push_back(mirror);
    return p;
}

constexpr double kHole = std::numbers::pi * 9.0 * 10.0;

} // namespace

TEST(Mirror, FeaturesAddedAndCutOnTheOtherSide) {
    Features p = makeFeatures();
    p.m.feature(p.mirror)->mirror.features = {p.boss, p.cut};
    doc::rebuild(p.m);
    const doc::Feature* mirror = p.m.feature(p.mirror);
    ASSERT_EQ(mirror->state, doc::FeatureState::Ok) << mirror->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 1u); // the boss's image merged into the block
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 12000.0 - 2.0 * kHole + 2.0 * 125.0, 1e-6);
    EXPECT_TRUE(kernel::computeStats(p.m.bodies.front().shape).valid);
    double x0, y0, z0, x1, y1, z1;
    boundsOf(p.m.bodies.front().shape).Get(x0, y0, z0, x1, y1, z1);
    EXPECT_NEAR(z1, 15.0, 1e-6);
    // The images' faces carry the mirror's name.
    EXPECT_GT(namedWith(p.m.bodies.front().named, doc::namingKey(p.mirror) + "/Mirror("), 0);

    // The images follow the originals: a taller boss, both sides.
    p.m.feature(p.boss)->extrude.depth = 8.0;
    doc::rebuild(p.m);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 12000.0 - 2.0 * kHole + 2.0 * 200.0, 1e-6);
}

TEST(Mirror, AFaceMirrorsTheFeatureThatMadeIt) {
    Features p = makeFeatures();
    doc::rebuild(p.m);
    // A side face of the boss.
    const kernel::NamedShape& body = p.m.bodies.front().named;
    const std::string bossKey = doc::namingKey(p.boss) + "/";
    TopoDS_Face side;
    for (const auto& [face, name] : body.faces) {
        if (name.rfind(bossKey + "Side", 0) == 0) {
            side = face;
            break;
        }
    }
    ASSERT_FALSE(side.IsNull());
    p.m.feature(p.mirror)->mirror.faces = {kernel::referenceTo(body, side)};
    doc::rebuild(p.m);
    const doc::Feature* mirror = p.m.feature(p.mirror);
    ASSERT_EQ(mirror->state, doc::FeatureState::Ok) << mirror->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 12000.0 - kHole + 2.0 * 125.0, 1e-6);

    // Saved and loaded.
    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("mirror.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(p.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    ASSERT_NE(loaded.model.feature(p.mirror), nullptr);
    EXPECT_TRUE(loaded.model.feature(p.mirror)->mirror == p.m.feature(p.mirror)->mirror);
    EXPECT_NEAR(volumeOf(loaded.model.bodies.front()), 12000.0 - kHole + 2.0 * 125.0, 1e-6);

    // The mirror itself is no feature it can copy: refused, not a crash.
    p.m.feature(p.mirror)->mirror.faces.clear();
    p.m.feature(p.mirror)->mirror.features = {p.mirror};
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.mirror)->state, doc::FeatureState::Error);
}

TEST(Mirror, AMirroredCutThatMissesIsAWarning) {
    Features p = makeFeatures();
    // About a plane past the end of the block: the hole's image lands in the air.
    doc::Feature plane;
    plane.type = doc::FeatureType::Plane;
    plane.name = QStringLiteral("Plane1");
    plane.plane.base.standard = 2;
    plane.plane.distance = 40.0;
    p.m.features.insert(p.m.features.end() - 1, plane);
    p.m.feature(p.mirror)->mirror.plane = doc::PlaneRef{};
    p.m.feature(p.mirror)->mirror.plane.feature = plane.id;
    p.m.feature(p.mirror)->mirror.features = {p.cut};
    doc::rebuild(p.m);
    const doc::Feature* mirror = p.m.feature(p.mirror);
    EXPECT_EQ(mirror->state, doc::FeatureState::Warning) << mirror->message.toStdString();
    EXPECT_NE(mirror->message.indexOf(QStringLiteral("miss")), -1);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 12000.0 - kHole + 125.0, 1e-6);
}
