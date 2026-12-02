// Draft: the kernel operation, the feature in a part's history (references to the neutral plane and
// the faces survive upstream edits), and saving it in a .blpart file.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl;
using sketch::P2;

namespace {

const gp_Ax3 kFront(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
const gp_Dir kUp(0, 0, 1);

double tanDeg(double degrees) { return std::tan(degrees * std::numbers::pi / 180.0); }

// A solid `h` tall whose sections are rectangles growing linearly from `a1` x `b1` to `a2` x `b2`.
double prismatoid(double a1, double b1, double a2, double b2, double h) {
    return h / 6.0 * (a1 * b1 + 4.0 * (a1 + a2) / 2.0 * (b1 + b2) / 2.0 + a2 * b2);
}

// The flat face of `shape` whose outward normal is `n` (the one furthest along it).
TopoDS_Face faceFacing(const kernel::NamedShape& shape, const gp_Dir& n) {
    TopoDS_Face best;
    double furthest = -1e100;
    for (const auto& [face, name] : shape.faces) {
        const auto plane = kernel::planeOfFace(face);
        if (plane && plane->Axis().Direction().IsEqual(n, 1e-9)) {
            const double along = gp_Vec(plane->Location().XYZ()).Dot(gp_Vec(n));
            if (along > furthest) {
                furthest = along;
                best = face;
            }
        }
    }
    return best;
}

// The faces of `shape` square to the Z axis (the sides of a block standing on the XY plane).
std::vector<TopoDS_Face> sides(const kernel::NamedShape& shape) {
    std::vector<TopoDS_Face> out;
    for (const auto& [face, name] : shape.faces) {
        const auto plane = kernel::planeOfFace(face);
        if (plane && std::abs(plane->Axis().Direction().Z()) < 1e-9) {
            out.push_back(face);
        }
    }
    return out;
}

double areaOf(const TopoDS_Shape& face) {
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.Mass();
}

int namedWith(const kernel::NamedShape& shape, const std::string& prefix) {
    int n = 0;
    for (const auto& [face, name] : shape.faces) {
        n += name.rfind(prefix, 0) == 0 ? 1 : 0;
    }
    return n;
}

kernel::NamedShape box() { return kernel::namedImport(BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), "Box"); }

// A 40 x 30 x `depth` block extruded from a rectangle on the Front plane, its four sides drafted 3
// degrees about the face it was extruded from.
struct Part {
    doc::PartModel m;
    QUuid sketch, boss, draft;
};
Part makeDraftedBlock(double depth = 10.0) {
    Part p;
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch1");
    s.plane = kFront;
    sketch::addRectangle(s.sketch, P2{0, 0}, P2{40, 30});
    p.sketch = s.id;
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    p.m.features.push_back(entry);
    p.m.sketches.push_back(std::move(s));

    doc::Feature boss;
    boss.type = doc::FeatureType::Extrude;
    boss.name = QStringLiteral("Extrude1");
    boss.body = QUuid::createUuid();
    boss.extrude.sketch = p.sketch;
    boss.extrude.depth = depth;
    p.boss = boss.id;
    p.m.features.push_back(boss);
    doc::rebuild(p.m);

    const kernel::NamedShape& body = p.m.bodies.front().named;
    doc::Feature draft;
    draft.type = doc::FeatureType::Draft;
    draft.name = QStringLiteral("Draft1");
    draft.draft.neutral = kernel::referenceTo(body, faceFacing(body, kUp.Reversed()));
    for (const TopoDS_Face& face : sides(body)) {
        draft.draft.faces.push_back(kernel::referenceTo(body, face));
    }
    draft.draft.angle = 3.0;
    p.draft = draft.id;
    p.m.features.push_back(draft);
    doc::rebuild(p.m);
    return p;
}

double volumeOf(const doc::PartModel& m) { return kernel::computeStats(m.bodies.front().shape).volume; }

} // namespace

TEST(Draft, TapersABoxInwards) {
    const kernel::NamedShape b = box();
    const gp_Pln floor(gp_Pnt(0, 0, 0), kUp);
    std::string error;
    const kernel::NamedShape r = kernel::draft(b, sides(b), floor, kUp, 5.0, "D", &error);
    ASSERT_FALSE(r.isNull()) << error;
    const double t = 10.0 * tanDeg(5.0);
    const auto stats = kernel::computeStats(r.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.volume, prismatoid(40, 20, 40 - 2 * t, 20 - 2 * t, 10), 1e-6);
    EXPECT_NEAR(areaOf(faceFacing(r, kUp)), (40 - 2 * t) * (20 - 2 * t), 1e-6);
    EXPECT_NEAR(areaOf(faceFacing(r, kUp.Reversed())), 40.0 * 20.0, 1e-6); // the neutral face stays
    EXPECT_EQ(namedWith(r, "Box/"), 6); // every face keeps its name
    EXPECT_EQ(namedWith(r, "D/"), 0);
}

TEST(Draft, NegativeAngleWidens) {
    const kernel::NamedShape b = box();
    std::string error;
    const kernel::NamedShape r = kernel::draft(b, sides(b), gp_Pln(gp_Pnt(0, 0, 0), kUp), kUp, -5.0, "D", &error);
    ASSERT_FALSE(r.isNull()) << error;
    const double t = 10.0 * tanDeg(5.0);
    EXPECT_NEAR(kernel::computeStats(r.shape).volume, prismatoid(40, 20, 40 + 2 * t, 20 + 2 * t, 10), 1e-6);
}

TEST(Draft, NeutralPlaneInTheMiddle) {
    // About a plane half way up: narrower above it, wider below, the same section at the plane.
    const kernel::NamedShape b = box();
    std::string error;
    const kernel::NamedShape r = kernel::draft(b, sides(b), gp_Pln(gp_Pnt(0, 0, 5), kUp), kUp, 5.0, "D", &error);
    ASSERT_FALSE(r.isNull()) << error;
    const double t = 5.0 * tanDeg(5.0);
    EXPECT_NEAR(areaOf(faceFacing(r, kUp)), (40 - 2 * t) * (20 - 2 * t), 1e-6);
    EXPECT_NEAR(areaOf(faceFacing(r, kUp.Reversed())), (40 + 2 * t) * (20 + 2 * t), 1e-6);
    EXPECT_NEAR(kernel::computeStats(r.shape).volume, prismatoid(40 + 2 * t, 20 + 2 * t, 40 - 2 * t, 20 - 2 * t, 10),
                1e-6);
}

TEST(Draft, TurnsACylinderIntoACone) {
    const kernel::NamedShape c = kernel::namedImport(BRepPrimAPI_MakeCylinder(10.0, 20.0).Shape(), "C");
    std::vector<TopoDS_Face> round;
    for (const auto& [face, name] : c.faces) {
        if (!kernel::planeOfFace(face)) {
            round.push_back(face);
        }
    }
    ASSERT_EQ(round.size(), 1u);
    std::string error;
    const kernel::NamedShape r = kernel::draft(c, round, gp_Pln(gp_Pnt(0, 0, 0), kUp), kUp, 3.0, "D", &error);
    ASSERT_FALSE(r.isNull()) << error;
    const double top = 10.0 - 20.0 * tanDeg(3.0);
    const double cone = std::numbers::pi * 20.0 / 3.0 * (100.0 + 10.0 * top + top * top);
    EXPECT_NEAR(kernel::computeStats(r.shape).volume, cone, 1e-3);
    EXPECT_TRUE(kernel::computeStats(r.shape).valid);
}

TEST(Draft, RefusesBadInput) {
    const kernel::NamedShape b = box();
    const gp_Pln floor(gp_Pnt(0, 0, 0), kUp);
    std::string error;
    EXPECT_TRUE(kernel::draft(b, {}, floor, kUp, 5.0, "D", &error).isNull());
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_TRUE(kernel::draft(b, sides(b), floor, kUp, 0.0, "D", &error).isNull());
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_TRUE(kernel::draft(b, sides(b), floor, kUp, 89.5, "D", &error).isNull());
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_TRUE(kernel::draft(b, {faceFacing(b, kUp)}, floor, kUp, 5.0, "D", &error).isNull()); // parallel to it
    EXPECT_FALSE(error.empty());
}

TEST(Draft, FeatureFollowsUpstreamEdits) {
    Part p = makeDraftedBlock();
    ASSERT_EQ(p.m.feature(p.draft)->state, doc::FeatureState::Ok) << p.m.feature(p.draft)->message.toStdString();
    double t = 10.0 * tanDeg(3.0);
    EXPECT_NEAR(volumeOf(p.m), prismatoid(40, 30, 40 - 2 * t, 30 - 2 * t, 10), 1e-6);

    // A deeper block: the same faces, found by name, lean in further at the top.
    p.m.feature(p.boss)->extrude.depth = 25.0;
    doc::rebuild(p.m);
    const doc::Feature* draft = p.m.feature(p.draft);
    EXPECT_EQ(draft->state, doc::FeatureState::Ok) << draft->message.toStdString();
    t = 25.0 * tanDeg(3.0);
    EXPECT_NEAR(volumeOf(p.m), prismatoid(40, 30, 40 - 2 * t, 30 - 2 * t, 25), 1e-6);
    EXPECT_TRUE(kernel::computeStats(p.m.bodies.front().shape).valid);

    // Steep enough for the sides to cross before the top: an error, the block untouched.
    p.m.feature(p.draft)->draft.angle = 60.0;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.draft)->state, doc::FeatureState::Error);
    EXPECT_NEAR(volumeOf(p.m), 40.0 * 30.0 * 25.0, 1e-6);

    // No neutral plane: the user is asked for one.
    p.m.feature(p.draft)->draft.angle = 3.0;
    p.m.feature(p.draft)->draft.neutral = {};
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.draft)->state, doc::FeatureState::Error);
}

TEST(Draft, SavesAndLoads) {
    Part p = makeDraftedBlock();
    p.m.feature(p.draft)->draft.reverse = true;
    p.m.feature(p.draft)->draft.angle = 2.0;
    p.m.draftCount = 1;
    doc::rebuild(p.m);
    const double volume = volumeOf(p.m);
    const double t = 10.0 * tanDeg(2.0);
    EXPECT_NEAR(volume, prismatoid(40, 30, 40 + 2 * t, 30 + 2 * t, 10), 1e-6);

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("draft.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(p.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const doc::Feature* draft = loaded.model.feature(p.draft);
    ASSERT_NE(draft, nullptr);
    EXPECT_EQ(draft->type, doc::FeatureType::Draft);
    EXPECT_TRUE(draft->draft == p.m.feature(p.draft)->draft);
    EXPECT_EQ(draft->state, doc::FeatureState::Ok);
    EXPECT_EQ(loaded.model.draftCount, 1);
    EXPECT_NEAR(volumeOf(loaded.model), volume, 1e-6);
}

TEST(Draft, NamedFacesReadTheirOutwardNormals) {
    // The faces an extrusion names sit in the body as they do in the solid, so a flat face's
    // normal points out of the material (the neutral plane above relies on it).
    Part p = makeDraftedBlock();
    const kernel::NamedShape& body = p.m.features[1].after->bodies.front().shape;
    ASSERT_EQ(body.faces.size(), 6u);
    for (const auto& [face, name] : body.faces) {
        bool found = false;
        for (TopExp_Explorer ex(body.shape, TopAbs_FACE); ex.More(); ex.Next()) {
            if (ex.Current().IsSame(face)) {
                EXPECT_EQ(ex.Current().Orientation(), face.Orientation()) << name;
                found = true;
            }
        }
        EXPECT_TRUE(found) << name;
    }
    const std::vector<TopoDS_Face> start = body.find(doc::namingKey(p.boss) + "/StartCap");
    ASSERT_EQ(start.size(), 1u);
    const auto plane = kernel::planeOfFace(start.front());
    ASSERT_TRUE(plane.has_value());
    EXPECT_TRUE(plane->Axis().Direction().IsEqual(kUp.Reversed(), 1e-9));
}
