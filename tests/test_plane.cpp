// Reference planes: offsets from default planes, other planes and faces; sketches on them follow
// them through rebuilds and saving.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

using namespace bl;
using sketch::P2;

namespace {

doc::Feature planeFeature(const doc::PlaneRef& base, double distance, bool flip = false) {
    doc::Feature f;
    f.type = doc::FeatureType::Plane;
    f.name = QStringLiteral("Plane");
    f.plane.base = base;
    f.plane.distance = distance;
    f.plane.flip = flip;
    return f;
}

doc::PlaneRef standard(int which) {
    doc::PlaneRef r;
    r.standard = which;
    return r;
}

doc::PlaneRef onFeature(const QUuid& id) {
    doc::PlaneRef r;
    r.feature = id;
    return r;
}

const doc::BuiltPlane* builtPlane(const doc::PartModel& m, const QUuid& id) {
    for (const doc::BuiltPlane& p : m.planes) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

// A sketch (a rectangle) and an extrude of it; the sketch is on `plane` (a reference plane) or on
// the Front plane.
QUuid addSketchAndBoss(doc::PartModel& m, const QUuid& plane, double depth, QUuid* bossId = nullptr) {
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch");
    s.plane = doc::standardPlane(0);
    s.onPlane = plane;
    sketch::addRectangle(s.sketch, P2{0, 0}, P2{40, 30});
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    m.sketches.push_back(std::move(s));

    doc::Feature boss;
    boss.type = doc::FeatureType::Extrude;
    boss.name = QStringLiteral("Extrude");
    boss.body = QUuid::createUuid();
    boss.extrude.sketch = entry.id;
    boss.extrude.depth = depth;
    boss.extrude.merge = false;
    if (bossId) {
        *bossId = boss.id;
    }
    m.features.push_back(boss);
    return entry.id;
}

// The Z range of a body.
std::pair<double, double> zRange(const doc::Body& b) {
    Bnd_Box box;
    BRepBndLib::Add(b.shape, box);
    box.SetGap(0.0);
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return {z0, z1};
}

} // namespace

TEST(Plane, OffsetFromADefaultPlane) {
    doc::PartModel m;
    const doc::Feature top = planeFeature(standard(1), 15.0);
    m.features.push_back(top);
    doc::rebuild(m);
    ASSERT_EQ(m.feature(top.id)->state, doc::FeatureState::Ok) << m.feature(top.id)->message.toStdString();
    const doc::BuiltPlane* p = builtPlane(m, top.id);
    ASSERT_NE(p, nullptr);
    EXPECT_TRUE(p->axes.Location().IsEqual(gp_Pnt(0, 15, 0), 1e-9));
    EXPECT_TRUE(p->axes.Direction().IsEqual(gp_Dir(0, 1, 0), 1e-9));
}

TEST(Plane, ChainsAndFlips) {
    doc::PartModel m;
    const doc::Feature first = planeFeature(standard(0), 20.0);
    const doc::Feature second = planeFeature(onFeature(first.id), 5.0, true);
    m.features.push_back(first);
    m.features.push_back(second);
    doc::rebuild(m);
    const doc::BuiltPlane* p = builtPlane(m, second.id);
    ASSERT_NE(p, nullptr);
    EXPECT_NEAR(p->axes.Location().Z(), 15.0, 1e-9);

    // The first plane moves: the second goes with it.
    m.feature(first.id)->plane.distance = 50.0;
    doc::rebuild(m);
    EXPECT_NEAR(builtPlane(m, second.id)->axes.Location().Z(), 45.0, 1e-9);

    // The first plane is suppressed: the second has nothing to stand on.
    m.feature(first.id)->suppressed = true;
    doc::rebuild(m);
    EXPECT_EQ(m.feature(second.id)->state, doc::FeatureState::Error);
    EXPECT_EQ(builtPlane(m, second.id), nullptr);
}

TEST(Plane, FromAFaceFollowsTheFace) {
    doc::PartModel m;
    QUuid boss;
    addSketchAndBoss(m, {}, 10.0, &boss);
    doc::rebuild(m);
    const kernel::NamedShape& body = m.bodies.front().named;
    const std::vector<TopoDS_Face> cap = body.find(doc::namingKey(boss) + "/EndCap");
    ASSERT_EQ(cap.size(), 1u);
    doc::PlaneRef r;
    r.face = kernel::referenceTo(body, cap.front());
    const doc::Feature plane = planeFeature(r, 5.0);
    m.features.push_back(plane);
    doc::rebuild(m);
    ASSERT_NE(builtPlane(m, plane.id), nullptr) << m.feature(plane.id)->message.toStdString();
    EXPECT_NEAR(builtPlane(m, plane.id)->axes.Location().Z(), 15.0, 1e-9);
    EXPECT_TRUE(builtPlane(m, plane.id)->axes.Direction().IsEqual(gp_Dir(0, 0, 1), 1e-9));

    m.feature(boss)->extrude.depth = 20.0;
    doc::rebuild(m);
    EXPECT_NEAR(builtPlane(m, plane.id)->axes.Location().Z(), 25.0, 1e-9);
}

TEST(Plane, SketchOnAPlaneFollowsIt) {
    doc::PartModel m;
    const doc::Feature plane = planeFeature(standard(0), 30.0);
    m.features.push_back(plane);
    addSketchAndBoss(m, plane.id, 5.0);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    auto [z0, z1] = zRange(m.bodies.front());
    EXPECT_NEAR(z0, 30.0, 1e-6);
    EXPECT_NEAR(z1, 35.0, 1e-6);

    m.feature(plane.id)->plane.flip = true;
    doc::rebuild(m);
    std::tie(z0, z1) = zRange(m.bodies.front());
    EXPECT_NEAR(z0, -30.0, 1e-6);
    EXPECT_NEAR(z1, -25.0, 1e-6);

    // Without its plane the sketch fails, and so does the extrude that uses it.
    m.feature(plane.id)->suppressed = true;
    doc::rebuild(m);
    EXPECT_EQ(m.features[1].state, doc::FeatureState::Error);
    EXPECT_TRUE(m.bodies.empty());
}

TEST(Plane, SavesAndLoads) {
    doc::PartModel m;
    const doc::Feature plane = planeFeature(standard(2), 12.5, true);
    m.features.push_back(plane);
    const QUuid sketch = addSketchAndBoss(m, plane.id, 5.0);
    m.planeCount = 1;
    doc::rebuild(m);

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("plane.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const doc::Feature* f = loaded.model.feature(plane.id);
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(f->type, doc::FeatureType::Plane);
    EXPECT_TRUE(f->plane == plane.plane);
    EXPECT_EQ(loaded.model.planeCount, 1);
    ASSERT_NE(loaded.model.sketch(sketch), nullptr);
    EXPECT_EQ(loaded.model.sketch(sketch)->onPlane, plane.id);
    const doc::BuiltPlane* p = builtPlane(loaded.model, plane.id);
    ASSERT_NE(p, nullptr);
    EXPECT_NEAR(p->axes.Location().X(), -12.5, 1e-9);
    ASSERT_EQ(loaded.model.bodies.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(loaded.model.bodies.front().shape).volume, 40.0 * 30.0 * 5.0, 1e-6);
}
