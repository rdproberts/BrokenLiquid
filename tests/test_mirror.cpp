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
