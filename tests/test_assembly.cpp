// Assemblies (Phase 4): components placing real part files, mates on their faces and edges, the
// .blasm file, files that moved or went missing, and dragging.

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyModel.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "sketch/Geometry.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Quaternion.hxx>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <numbers>

using namespace bl;
using assembly::AssemblyModel;
using assembly::Component;
using assembly::Mate;
using assembly::MateRef;
using assembly::MateState;
using assembly::MateType;
using sketch::P2;

namespace {

const gp_Ax3 kFront(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));

// A part made of one sketch on the front plane extruded by `depth`.
doc::PartModel extrudedPart(const std::function<void(sketch::Sketch&)>& draw, double depth) {
    doc::PartModel m;
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch1");
    s.plane = kFront;
    draw(s.sketch);
    doc::Feature sketchEntry;
    sketchEntry.id = s.id;
    sketchEntry.type = doc::FeatureType::Sketch;
    m.features.push_back(sketchEntry);
    doc::Feature extrude;
    extrude.type = doc::FeatureType::Extrude;
    extrude.name = QStringLiteral("Extrude1");
    extrude.body = QUuid::createUuid();
    extrude.extrude.sketch = s.id;
    extrude.extrude.depth = depth;
    m.features.push_back(extrude);
    m.sketches.push_back(std::move(s));
    return m;
}

// 40 x 30 x 10 plate with a 10 mm hole through its middle, at (20, 15).
doc::PartModel plate() {
    return extrudedPart(
        [](sketch::Sketch& s) {
            sketch::addRectangle(s, P2{0, 0}, P2{40, 30});
            s.addCircle(20, 15, 5);
        },
        10.0);
}

// A 10 mm pin, 30 long, along +Z from its origin.
doc::PartModel pin() {
    return extrudedPart([](sketch::Sketch& s) { s.addCircle(0, 0, 5); }, 30.0);
}

QString savedPart(const doc::PartModel& part, const QString& path) {
    QString error;
    EXPECT_TRUE(doc::savePart(part, path, &error)) << error.toStdString();
    return path;
}

// A reference to the first face of the built part that `pick` accepts.
kernel::FaceRef faceOf(const doc::PartModel& part, const std::function<bool(const TopoDS_Face&)>& pick) {
    for (const doc::Body& b : part.bodies) {
        for (const auto& [face, name] : b.named.faces) {
            if (pick(face)) {
                return kernel::referenceTo(b.named, face);
            }
        }
    }
    ADD_FAILURE() << "no such face";
    return {};
}

std::function<bool(const TopoDS_Face&)> flatAt(double z, double nz) {
    return [z, nz](const TopoDS_Face& f) {
        const std::optional<gp_Pln> p = kernel::planeOfFace(f);
        return p && std::abs(p->Axis().Direction().Z() - nz) < 1e-9 && std::abs(p->Location().Z() - z) < 1e-9;
    };
}
std::function<bool(const TopoDS_Face&)> cylinder(double radius) {
    return [radius](const TopoDS_Face& f) {
        BRepAdaptor_Surface s(f);
        return s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - radius) < 1e-9;
    };
}

MateRef faceRef(const Component& c, const kernel::FaceRef& face) {
    MateRef r;
    r.kind = MateRef::Kind::Face;
    r.component = c.id;
    r.face = face;
    return r;
}

Mate mateOf(AssemblyModel& model, MateType type, const MateRef& a, const MateRef& b) {
    Mate m;
    m.type = type;
    m.name = assembly::mateName(model, type);
    m.refs = {a, b};
    return m;
}

Component componentOf(const AssemblyModel& model, const QString& file) {
    Component c;
    c.file = file;
    c.name = assembly::componentName(model, file);
    return c;
}

gp_Pnt placed(const Component& c, const gp_Pnt& p) { return p.Transformed(c.placement.trsf()); }
gp_Dir placed(const Component& c, const gp_Dir& d) { return d.Transformed(c.placement.trsf()); }

// A plate (fixed) and a pin put through its hole, standing on its top face. Fills `cache`.
struct PinInPlate {
    QTemporaryDir dir;
    QString plateFile, pinFile;
    AssemblyModel model;
    assembly::PartCache cache;

    PinInPlate() {
        QDir(dir.path()).mkdir(QStringLiteral("parts"));
        plateFile = savedPart(plate(), dir.filePath(QStringLiteral("parts/plate.blpart")));
        pinFile = savedPart(pin(), dir.filePath(QStringLiteral("parts/pin.blpart")));

        Component base = componentOf(model, plateFile);
        base.fixed = true;
        model.components.push_back(base);
        Component p = componentOf(model, pinFile);
        p.placement.position = gp_XYZ(70, -20, 35); // somewhere off to the side, tilted
        p.placement.rotation = gp_Quaternion(gp_Vec(1, 1, 0).Normalized(), 0.4);
        model.components.push_back(p);
        assembly::rebuild(model, cache, dir.path()); // loads the parts: their faces are known now

        const doc::PartModel& platePart = *model.components[0].part;
        const doc::PartModel& pinPart = *model.components[1].part;
        // Each new mate takes the alignment that moves the pin least, as when made in the app.
        Mate axis = mateOf(model, MateType::Concentric, faceRef(model.components[1], faceOf(pinPart, cylinder(5))),
                           faceRef(model.components[0], faceOf(platePart, cylinder(5))));
        assembly::orient(model, axis);
        model.mates.push_back(axis);
        Mate seat = mateOf(model, MateType::Coincident, faceRef(model.components[1], faceOf(pinPart, flatAt(0, -1))),
                           faceRef(model.components[0], faceOf(platePart, flatAt(10, 1))));
        assembly::orient(model, seat);
        model.mates.push_back(seat);
    }
};

void expectPinSeated(const Component& pinComponent) {
    const gp_Pnt bottom = placed(pinComponent, gp_Pnt(0, 0, 0));
    const gp_Pnt top = placed(pinComponent, gp_Pnt(0, 0, 30));
    // On the hole's axis (x 20, y 15), standing on the top face (z 10), whichever way it points.
    EXPECT_NEAR(bottom.X(), 20.0, 1e-6);
    EXPECT_NEAR(bottom.Y(), 15.0, 1e-6);
    EXPECT_NEAR(top.X(), 20.0, 1e-6);
    EXPECT_NEAR(top.Y(), 15.0, 1e-6);
    EXPECT_NEAR(bottom.Z(), 10.0, 1e-6);
    EXPECT_NEAR(top.Z(), 40.0, 1e-6);
}

} // namespace

TEST(Assembly, MatesOnRealFacesPlaceThePin) {
    PinInPlate a;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    ASSERT_EQ(a.model.components[1].state, assembly::ComponentState::Ok);
    for (const Mate& m : a.model.mates) {
        EXPECT_EQ(m.state, MateState::Ok) << m.name.toStdString() << ": " << m.message.toStdString();
    }
    expectPinSeated(a.model.components[1]);
    EXPECT_EQ(a.model.components[0].freedom, 0); // fixed
    EXPECT_EQ(a.model.components[1].freedom, 1); // turning about its axis
    EXPECT_EQ(a.model.components[0].name.toStdString(), "plate<1>");
    EXPECT_EQ(a.model.mates[0].name.toStdString(), "Concentric1");
    EXPECT_EQ(a.model.mates[1].alignment, assembly::Alignment::AntiAligned); // face to face
}

TEST(Assembly, ComponentsOfOneFileShareTheBuiltPart) {
    PinInPlate a;
    for (int i = 0; i < 3; ++i) {
        a.model.components.push_back(componentOf(a.model, a.pinFile));
    }
    assembly::rebuild(a.model, a.cache, a.dir.path());
    EXPECT_EQ(a.cache.size(), 2u);
    EXPECT_EQ(a.model.components[1].part.get(), a.model.components[4].part.get());
    EXPECT_EQ(a.model.components[4].name.toStdString(), "pin<4>");
    EXPECT_EQ(a.model.components[4].freedom, 6);
}

TEST(Assembly, FileRoundTrip) {
    PinInPlate a;
    a.model.mates.push_back(mateOf(a.model, MateType::Distance, MateRef{.kind = MateRef::Kind::Plane, .plane = 1},
                                   MateRef{.kind = MateRef::Kind::Origin, .component = a.model.components[0].id}));
    a.model.mates.back().value = 12.5;
    a.model.mates.back().suppressed = true;
    a.model.properties.push_back({QStringLiteral("Part number"), QStringLiteral("A-100")});
    assembly::rebuild(a.model, a.cache, a.dir.path());
    const QString path = a.dir.filePath(QStringLiteral("pin in plate.blasm"));
    QString error;
    ASSERT_TRUE(assembly::saveAssembly(a.model, path, &error)) << error.toStdString();

    assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    const AssemblyModel& m = loaded.model;
    EXPECT_EQ(m.fileId, a.model.fileId);
    EXPECT_EQ(m.properties, a.model.properties);
    ASSERT_EQ(m.components.size(), 2u);
    for (size_t i = 0; i < 2; ++i) {
        const Component& was = a.model.components[i];
        const Component& is = m.components[i];
        EXPECT_EQ(is.id, was.id);
        EXPECT_EQ(is.name, was.name);
        EXPECT_EQ(QDir::cleanPath(is.file), QDir::cleanPath(was.file));
        EXPECT_EQ(is.fileId, was.fileId);
        EXPECT_FALSE(is.fileId.isNull());
        EXPECT_EQ(is.placement, was.placement);
        EXPECT_EQ(is.fixed, was.fixed);
    }
    ASSERT_EQ(m.mates.size(), 3u);
    for (size_t i = 0; i < 3; ++i) {
        const Mate& was = a.model.mates[i];
        const Mate& is = m.mates[i];
        EXPECT_EQ(is.id, was.id);
        EXPECT_EQ(is.name, was.name);
        EXPECT_EQ(is.type, was.type);
        EXPECT_EQ(is.refs, was.refs);
        EXPECT_EQ(is.alignment, was.alignment);
        EXPECT_EQ(is.flip, was.flip);
        EXPECT_EQ(is.value, was.value);
        EXPECT_EQ(is.suppressed, was.suppressed);
    }

    // Opened again, it solves to the same place without moving anything.
    AssemblyModel reopened = loaded.model;
    assembly::rebuild(reopened, a.cache, a.dir.path());
    expectPinSeated(reopened.components[1]);
    EXPECT_EQ(reopened.mates[2].state, MateState::Suppressed);

    // Not an assembly.
    EXPECT_FALSE(assembly::loadAssembly(a.plateFile).ok);
}

TEST(Assembly, FindsPartFilesThatMovedAndReportsMissingOnes) {
    PinInPlate a;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    const QString path = a.dir.filePath(QStringLiteral("a.blasm"));
    ASSERT_TRUE(assembly::saveAssembly(a.model, path));

    // The parts folder is renamed: neither the relative nor the absolute path works, the ids do.
    ASSERT_TRUE(QDir(a.dir.path()).rename(QStringLiteral("parts"), QStringLiteral("renamed")));
    assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
    ASSERT_TRUE(loaded.ok);
    assembly::PartCache cache;
    assembly::rebuild(loaded.model, cache, a.dir.path());
    for (const Component& c : loaded.model.components) {
        EXPECT_EQ(c.state, assembly::ComponentState::Ok) << c.message.toStdString();
        EXPECT_TRUE(c.file.contains(QLatin1String("renamed"))) << c.file.toStdString();
    }
    expectPinSeated(loaded.model.components[1]);

    // The pin is deleted: it is missing and its mates are broken; the plate is unaffected.
    ASSERT_TRUE(QFile::remove(a.dir.filePath(QStringLiteral("renamed/pin.blpart"))));
    loaded = assembly::loadAssembly(path);
    assembly::rebuild(loaded.model, cache, a.dir.path());
    EXPECT_EQ(loaded.model.components[0].state, assembly::ComponentState::Ok);
    EXPECT_EQ(loaded.model.components[1].state, assembly::ComponentState::Missing);
    EXPECT_FALSE(loaded.model.components[1].message.isEmpty());
    for (const Mate& m : loaded.model.mates) {
        EXPECT_EQ(m.state, MateState::Broken);
    }
}

TEST(Assembly, BrokenAndConflictingMatesAreExplained) {
    PinInPlate a;
    // A face reference that matches nothing in the part.
    MateRef gone = a.model.mates[1].refs[0];
    gone.face.name = "Nowhere/Face";
    gone.face.signature.surface = GeomAbs_Torus;
    gone.face.signature.centroid = gp_Pnt(1000, 1000, 1000);
    gone.face.signature.area = 1e6;
    a.model.mates.push_back(mateOf(a.model, MateType::Coincident, gone, a.model.mates[1].refs[1]));
    // The pin's top on the plate's top as well: cannot hold with the seat.
    const doc::PartModel& pinPart = *a.model.components[1].part;
    Mate top = mateOf(a.model, MateType::Coincident, faceRef(a.model.components[1], faceOf(pinPart, flatAt(30, 1))),
                      a.model.mates[1].refs[1]);
    a.model.mates.push_back(top);
    assembly::rebuild(a.model, a.cache, a.dir.path());

    EXPECT_EQ(a.model.mates[0].state, MateState::Ok);
    EXPECT_EQ(a.model.mates[1].state, MateState::Ok);
    EXPECT_EQ(a.model.mates[2].state, MateState::Broken) << a.model.mates[2].message.toStdString();
    EXPECT_EQ(a.model.mates[3].state, MateState::Conflicting);
    EXPECT_TRUE(a.model.mates[3].message.contains(QLatin1String("Coincident1"))) << a.model.mates[3].message.toStdString();
    expectPinSeated(a.model.components[1]);
}

TEST(Assembly, DraggingTurnsThePinAboutItsAxisOnly) {
    PinInPlate a;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    const Component& p = a.model.components[1];
    const gp_Pnt handle(5, 0, 30); // a point on the pin's top rim
    const gp_Pnt before = placed(p, handle);
    // Pulled sideways and up: it can only turn, so the rim point swings round towards the pull.
    const gp_Pnt pull(20 - 30, 15 + 30, 80);
    assembly::solve(a.model, assembly::Drag{p.id, handle, pull});
    expectPinSeated(a.model.components[1]);
    const gp_Pnt after = placed(a.model.components[1], handle);
    EXPECT_NEAR(after.Z(), before.Z(), 1e-6);
    const gp_Vec towards(gp_Pnt(20, 15, after.Z()), gp_Pnt(pull.X(), pull.Y(), after.Z()));
    const gp_Vec rim(gp_Pnt(20, 15, after.Z()), after);
    EXPECT_GT(rim.Normalized().Dot(towards.Normalized()), 0.999);
}

TEST(Assembly, PickedShapesBecomeMatesThatFitThem) {
    using Kind = assembly::solver::Primitive::Kind;
    PinInPlate a;
    Component& plateC = a.model.components[0];
    Component& pinC = a.model.components[1];
    // Every face and edge of the pin can be referred to, and leads back to itself.
    for (const TopAbs_ShapeEnum type : {TopAbs_FACE, TopAbs_EDGE}) {
        for (TopExp_Explorer it(pinC.part->bodies.front().shape, type); it.More(); it.Next()) {
            const std::optional<MateRef> ref = assembly::referenceTo(pinC, it.Current());
            ASSERT_TRUE(ref);
            EXPECT_EQ(ref->component, pinC.id);
            EXPECT_TRUE(assembly::referencedShape(*ref, pinC.part.get()).IsSame(it.Current()));
        }
    }
    EXPECT_FALSE(assembly::referenceTo(pinC, plateC.part->bodies.front().shape)); // a solid
    for (TopExp_Explorer it(plateC.part->bodies.front().shape, TopAbs_FACE); it.More(); it.Next()) {
        EXPECT_FALSE(assembly::referenceTo(pinC, it.Current())); // another part's face
    }

    EXPECT_EQ(assembly::matesFor(Kind::Plane, Kind::Plane).front(), MateType::Coincident);
    EXPECT_EQ(assembly::matesFor(Kind::Cylinder, Kind::Circle).front(), MateType::Concentric);
    EXPECT_EQ(assembly::matesFor(Kind::Cylinder, Kind::Plane).front(), MateType::Tangent);
    for (const MateType t : assembly::matesFor(Kind::Point, Kind::Point)) {
        EXPECT_NE(t, MateType::Parallel); // a point has no direction
    }

    // The gap and the angle between the plate's top and the pin's end as they sit now.
    pinC.placement = {};
    pinC.placement.position = gp_XYZ(0, 0, 17);
    Mate m = a.model.mates[1];
    m.type = MateType::Distance;
    EXPECT_NEAR(assembly::measured(a.model, m).value_or(-1), 7.0, 1e-9);
    m.type = MateType::Angle;
    EXPECT_NEAR(assembly::measured(a.model, m).value_or(-1), 180.0, 1e-6);
    m.type = MateType::Parallel;
    EXPECT_FALSE(assembly::measured(a.model, m));
}

TEST(Assembly, DocumentPreviewsDragsAndUndoes) {
    PinInPlate a;
    const Mate seat = a.model.mates.back();
    a.model.mates.pop_back(); // the pin slides and turns in the hole
    assembly::AssemblyDocument d(QStringLiteral("a"), a.model, a.cache);
    int changes = 0, steps = 0;
    QObject::connect(&d, &doc::DocumentBase::modelChanged, &d, [&changes] { ++changes; });
    QObject::connect(&d, &doc::DocumentBase::historyChanged, &d, [&steps] { ++steps; });
    const QUuid pinId = d.model().components[1].id;
    const assembly::Placement start = d.model().components[1].placement;
    EXPECT_EQ(d.model().components[1].freedom, 2);

    // A preview shows the mate without a step; cancelled, everything is back.
    d.preview([&seat](AssemblyModel& m) { m.mates.push_back(seat); });
    EXPECT_EQ(d.model().mates.size(), 2u);
    EXPECT_EQ(d.committed().mates.size(), 1u);
    expectPinSeated(d.model().components[1]);
    d.preview([&seat](AssemblyModel& m) { m.mates.push_back(seat); }); // again: not a second one
    EXPECT_EQ(d.model().mates.size(), 2u);
    d.cancelDrag();
    EXPECT_EQ(d.model().mates.size(), 1u);
    EXPECT_TRUE(d.model().components[1].placement == start);
    EXPECT_FALSE(d.canUndo());
    EXPECT_EQ(steps, 0);

    // Turned about a skew axis: only the turn about the hole's axis is left of it.
    gp_Trsf skew;
    skew.SetRotation(gp_Ax1(gp_Pnt(20, 15, 20), gp_Dir(0.3, 0.2, 1.0)), 0.5);
    d.turn(pinId, skew);
    d.turn(pinId, skew);
    EXPECT_TRUE(d.dragging());
    d.endDrag(QStringLiteral("Rotate Component"));
    EXPECT_FALSE(d.dragging());
    const Component turned = d.model().components[1];
    EXPECT_NEAR(std::abs(placed(turned, gp_Dir(0, 0, 1)).Z()), 1.0, 1e-9);
    EXPECT_NEAR(placed(turned, gp_Pnt(0, 0, 0)).X(), 20.0, 1e-6);
    EXPECT_GT(placed(turned, gp_Dir(1, 0, 0)).Angle(gp_Dir(1, 0, 0).Transformed(start.trsf())), 0.8);
    EXPECT_EQ(d.undoLabel(), QStringLiteral("Rotate Component"));
    EXPECT_EQ(steps, 1);

    // A mate as a transaction, then back through both steps.
    EXPECT_TRUE(d.transact(QStringLiteral("Mate"), [&seat](AssemblyModel& m) {
        m.mates.push_back(seat);
        return true;
    }));
    EXPECT_EQ(d.model().components[1].freedom, 1);
    d.undo();
    EXPECT_EQ(d.model().mates.size(), 1u);
    EXPECT_TRUE(d.model().components[1].placement == turned.placement);
    d.undo();
    EXPECT_TRUE(d.model().components[1].placement == start);
    EXPECT_FALSE(d.isModified());
    EXPECT_GT(changes, 5);
}

TEST(Assembly, EdgesAndStandardPlanesGiveSolverGeometry) {
    const doc::PartModel part = [] {
        doc::PartModel m = pin();
        doc::rebuild(m);
        return m;
    }();
    MateRef top{.kind = MateRef::Kind::Face, .face = faceOf(part, flatAt(30, 1))};
    assembly::MateGeometry g = assembly::mateGeometry(top, &part);
    ASSERT_TRUE(g.primitive);
    EXPECT_EQ(g.primitive->kind, assembly::solver::Primitive::Kind::Plane);
    EXPECT_NEAR(g.primitive->point.z(), 30.0, 1e-9);
    EXPECT_NEAR(g.primitive->direction.z(), 1.0, 1e-9);

    MateRef side{.kind = MateRef::Kind::Face, .face = faceOf(part, cylinder(5))};
    g = assembly::mateGeometry(side, &part);
    ASSERT_TRUE(g.primitive);
    EXPECT_EQ(g.primitive->kind, assembly::solver::Primitive::Kind::Cylinder);
    EXPECT_NEAR(g.primitive->radius, 5.0, 1e-9);
    EXPECT_NEAR(std::abs(g.primitive->direction.z()), 1.0, 1e-9);
    EXPECT_NEAR(g.primitive->point.x(), 0.0, 1e-9);
    EXPECT_NEAR(g.primitive->point.z(), 15.0, 1e-6); // the middle of the face, on the axis

    // The pin's top circular edge.
    const doc::Body& body = part.bodies.front();
    MateRef rim{.kind = MateRef::Kind::Edge};
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(it.Current());
        BRepAdaptor_Curve c(edge);
        if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Z() - 30.0) < 1e-9) {
            rim.edge = kernel::edgeReferenceTo(body.named, edge);
        }
    }
    ASSERT_FALSE(rim.edge.isNull());
    g = assembly::mateGeometry(rim, &part);
    ASSERT_TRUE(g.primitive) << g.why.toStdString();
    EXPECT_EQ(g.primitive->kind, assembly::solver::Primitive::Kind::Circle);
    EXPECT_NEAR(g.primitive->point.z(), 30.0, 1e-9);
    EXPECT_NEAR(g.primitive->radius, 5.0, 1e-9);

    MateRef right{.kind = MateRef::Kind::Plane, .plane = 2};
    g = assembly::mateGeometry(right, nullptr);
    ASSERT_TRUE(g.primitive);
    EXPECT_NEAR(g.primitive->direction.x(), 1.0, 1e-12);

    // A face reference without its part.
    EXPECT_FALSE(assembly::mateGeometry(side, nullptr).primitive);

    const assembly::Extent e = assembly::extentOf(part);
    EXPECT_NEAR(e.middle.z(), 15.0, 1e-6);
    EXPECT_NEAR(e.size, 0.5 * std::sqrt(10.0 * 10.0 * 2 + 30.0 * 30.0), 0.1);
}
