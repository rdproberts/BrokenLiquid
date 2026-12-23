// Assemblies (Phase 4): components placing real part files, mates on their faces and edges, the
// .blasm file, files that moved or went missing, and dragging.

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyExchange.h"
#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyModel.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Bom.h"
#include "assembly/Interference.h"
#include "assembly/Mass.h"
#include "assembly/MateGeometry.h"
#include "assembly/Urdf.h"
#include "doc/Autosave.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "sketch/Geometry.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Quaternion.hxx>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <map>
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

TEST(Configuration, TwoOccurrencesAndMatesOnTheSameNamedFaces) {
    PinInPlate a;
    auto part = std::make_shared<doc::PartModel>(*a.model.components.front().part);
    part->configurations.push_back({"Thick", {{"Extrude1.Depth", "16mm"}}});
    part->configurations.push_back({"Off", {{"suppress:Extrude1", "true"}}});
    a.cache.put(a.plateFile, part);
    assembly::rebuild(a.model, a.cache, a.dir.path());
    expectPinSeated(a.model.components[1]);
    auto other = componentOf(a.model, a.plateFile);
    other.fixed = true;
    other.configuration = "Default";
    a.model.components.push_back(other);
    auto& first = a.model.components.front();
    first.configuration = "Thick";
    assembly::rebuild(a.model, a.cache, a.dir.path());
    ASSERT_TRUE(first.part && a.model.components.back().part);
    EXPECT_DOUBLE_EQ(first.part->features.back().extrude.depth, 16);
    EXPECT_DOUBLE_EQ(a.model.components.back().part->features.back().extrude.depth, 10);
    EXPECT_EQ(first.part, a.cache.get(a.plateFile, "Thick").part);
    for (const auto& mate : a.model.mates) {
        EXPECT_EQ(mate.state, MateState::Ok) << mate.message.toStdString();
    }
    EXPECT_NEAR(placed(a.model.components[1], gp_Pnt(0, 0, 0)).Z(), 16, 1e-6);
    const auto path = a.dir.filePath("variants.blasm");
    ASSERT_TRUE(assembly::saveAssembly(a.model, path));
    auto loaded = assembly::loadAssembly(path);
    ASSERT_TRUE(loaded.ok);
    EXPECT_EQ(loaded.model.components.front().configuration, "Thick");
    a.model.components.front().configuration = "Off";
    assembly::rebuild(a.model, a.cache, a.dir.path());
    EXPECT_EQ(a.model.mates.front().state, MateState::Broken);
    EXPECT_FALSE(a.model.mates.front().message.isEmpty());
    a.model.components.front().configuration = "Missing";
    assembly::rebuild(a.model, a.cache, a.dir.path());
    EXPECT_FALSE(a.model.components.front().part);
    EXPECT_TRUE(a.model.components.front().message.contains("Missing"));
}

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

TEST(Assembly, InterferencesAreOverlapsNotContacts) {
    PinInPlate a;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    // Standing on the plate above the hole: touching only.
    assembly::InterferenceResult r = assembly::findInterferences(a.model);
    EXPECT_LE(r.pairs, 1);
    EXPECT_EQ(r.failed, 0);
    EXPECT_TRUE(r.found.empty());

    // In the hole, an exact fit: its side on the hole's side all round.
    Component& pinC = a.model.components[1];
    pinC.placement = {};
    pinC.placement.position = gp_XYZ(20, 15, -5);
    r = assembly::findInterferences(a.model);
    EXPECT_TRUE(r.found.empty()) << r.found.front().volume;

    // Beside the hole: the pin goes through solid plate.
    pinC.placement.position = gp_XYZ(6, 6, -5);
    r = assembly::findInterferences(a.model);
    ASSERT_EQ(r.found.size(), 1u);
    EXPECT_NEAR(r.found[0].volume, std::numbers::pi * 25.0 * 10.0, 1e-3);
    EXPECT_FALSE(r.found[0].shape.IsNull());
    EXPECT_EQ(r.found[0].first, a.model.components[0].id);
    EXPECT_EQ(r.found[0].second, pinC.id);

    // Slightly too thick for the hole off its middle: a thin crescent is an overlap.
    pinC.placement.position = gp_XYZ(20.01, 15, -5);
    r = assembly::findInterferences(a.model);
    ASSERT_EQ(r.found.size(), 1u);
    EXPECT_NEAR(r.found[0].volume, 10.0 * 10.0 * 0.01, 0.01); // diameter x offset x depth

    // Far off, hidden or not asked for: nothing to compare.
    pinC.placement.position = gp_XYZ(6, 6, -5);
    EXPECT_TRUE(assembly::findInterferences(a.model, {pinC.id}).found.empty());
    pinC.hidden = true;
    EXPECT_TRUE(assembly::findInterferences(a.model).found.empty());
    pinC.hidden = false;
    pinC.placement.position = gp_XYZ(500, 0, 0);
    EXPECT_EQ(assembly::findInterferences(a.model).pairs, 0);

    // The caller can stop it.
    pinC.placement.position = gp_XYZ(6, 6, -5);
    r = assembly::findInterferences(a.model, {}, [](int, int) { return false; });
    EXPECT_TRUE(r.cancelled);
    EXPECT_TRUE(r.found.empty());

    // A copy of both, 100 along X and turned a quarter about Z: the copies sit as the first two do, so
    // they are compared once, and the answer moves to where they are.
    for (int k = 0; k < 2; ++k) {
        Component copy = a.model.components[static_cast<size_t>(k)];
        copy.id = QUuid::createUuid();
        gp_Trsf turn;
        turn.SetRotation(gp_Ax1(gp::Origin(), gp::DZ()), std::numbers::pi / 2);
        gp_Trsf move;
        move.SetTranslation(gp_Vec(100, 0, 0));
        copy.placement = assembly::Placement::of(move * turn * copy.placement.trsf());
        a.model.components.push_back(copy);
    }
    r = assembly::findInterferences(a.model);
    ASSERT_EQ(r.found.size(), 2u);
    EXPECT_NEAR(r.found[0].volume, r.found[1].volume, 1e-9);
    for (const assembly::Interference& i : r.found) {
        GProp_GProps props;
        BRepGProp::VolumeProperties(i.shape, props);
        const gp_Pnt pin(a.model.component(i.second)->placement.position); // on its axis
        // The shared volume is the pin where it goes through the plate.
        EXPECT_NEAR(props.Mass(), std::numbers::pi * 25.0 * 10.0, 1e-3);
        EXPECT_NEAR(props.CentreOfMass().X(), pin.X(), 1e-6) << pin.X();
        EXPECT_NEAR(props.CentreOfMass().Y(), pin.Y(), 1e-6) << pin.Y();
    }
}

TEST(Assembly, BillOfMaterialsCountsPartsByFile) {
    QTemporaryDir dir;
    doc::PartModel plateModel = plate();
    plateModel.properties = {{QStringLiteral("Part Number"), QStringLiteral("BL-0042")},
                             {QStringLiteral("Description"), QStringLiteral("Plate, \"drilled\"")},
                             {QStringLiteral("Finish"), QStringLiteral("Painted")}};
    plateModel.material = {QStringLiteral("Steel"), 8.0};
    const QString plateFile = savedPart(plateModel, dir.filePath(QStringLiteral("plate.blpart")));
    const QString pinFile = savedPart(pin(), dir.filePath(QStringLiteral("pin.blpart")));
    AssemblyModel model;
    for (const QString& file : {pinFile, plateFile, pinFile, pinFile}) {
        model.components.push_back(componentOf(model, file));
    }
    model.components[3].suppressed = true;
    assembly::PartCache cache;
    assembly::rebuild(model, cache, dir.path());

    const std::vector<assembly::BomItem> items = assembly::billOfMaterials(model);
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[0].number, 1);
    EXPECT_EQ(items[0].partNumber, QStringLiteral("pin")); // no property: the file's name
    EXPECT_EQ(items[0].quantity, 2);                       // the suppressed one is not counted
    EXPECT_EQ(items[0].mass, 0.0);                         // no material
    EXPECT_EQ(items[1].partNumber, QStringLiteral("BL-0042"));
    EXPECT_EQ(items[1].material, QStringLiteral("Steel"));
    EXPECT_NEAR(items[1].mass, (40.0 * 30.0 - std::numbers::pi * 25.0) * 10.0 * 0.008, 0.01);

    // A drawing's balloons and tables list the same items without weighing them.
    const std::vector<assembly::BomItem> listed = assembly::billOfMaterials(model, assembly::BomKind::TopLevel, false);
    ASSERT_EQ(listed.size(), items.size());
    for (size_t i = 0; i < items.size(); ++i) {
        EXPECT_EQ(listed[i].number, items[i].number);
        EXPECT_EQ(listed[i].partNumber, items[i].partNumber);
        EXPECT_EQ(listed[i].material, items[i].material);
        EXPECT_EQ(listed[i].quantity, items[i].quantity);
        EXPECT_EQ(listed[i].components, items[i].components);
        EXPECT_EQ(listed[i].mass, 0.0);
    }

    const QStringList lines = assembly::bomCsv(items, Units{}).split(QStringLiteral("\r\n"));
    ASSERT_EQ(lines.size(), 4); // header, two items, the end of the last line
    EXPECT_TRUE(lines[0].endsWith(QStringLiteral("Mass (g),Finish"))) << lines[0].toStdString();
    EXPECT_EQ(lines[1], QStringLiteral("1,pin,,,2,,"));
    EXPECT_TRUE(lines[2].startsWith(QStringLiteral("2,BL-0042,\"Plate, \"\"drilled\"\"\",Steel,1,"))) << lines[2].toStdString();
    EXPECT_TRUE(lines[2].endsWith(QStringLiteral(",Painted")));
}

TEST(Assembly, StepRoundTripKeepsPartsAndPlaces) {
    PinInPlate a;
    Component second = componentOf(a.model, a.pinFile); // the same part twice
    second.placement.position = gp_XYZ(60, 5, 0);
    second.placement.rotation = gp_Quaternion(gp_Vec(0, 1, 0), 0.7);
    a.model.components.push_back(second);
    assembly::rebuild(a.model, a.cache, a.dir.path());

    const assembly::AssemblyExport whole = assembly::exportOf(a.model, false);
    ASSERT_EQ(whole.parts.size(), 2u); // each part once
    ASSERT_EQ(whole.instances.size(), 3u);
    const std::filesystem::path step = a.dir.filePath(QStringLiteral("pin in plate.step")).toStdWString();
    const kernel::ExportResult written =
        kernel::exportAssembly("pin in plate", whole.parts, whole.instances, step, kernel::ExportFormat::Step);
    ASSERT_TRUE(written.ok) << written.error;

    const kernel::ImportResult imported = kernel::importStep(step);
    ASSERT_TRUE(imported.ok) << imported.error;
    const kernel::StepAssembly tree = kernel::assemblyOf(imported);
    EXPECT_TRUE(tree.structured);
    EXPECT_EQ(tree.parts.size(), 2u);
    ASSERT_EQ(tree.instances.size(), 3u);

    const QString folder = a.dir.filePath(QStringLiteral("opened/here"));
    const assembly::ImportedAssembly made =
        assembly::importStepAssembly(tree, QString::fromStdWString(step.wstring()), folder, Units{});
    ASSERT_TRUE(made.ok) << made.error.toStdString();
    EXPECT_EQ(made.files.size(), 2);
    AssemblyModel opened = made.model;
    assembly::PartCache cache;
    assembly::rebuild(opened, cache, folder);
    ASSERT_EQ(opened.components.size(), 3u);
    for (size_t i = 0; i < 3; ++i) {
        const Component& was = a.model.components[i];
        const Component& is = opened.components[i];
        EXPECT_EQ(is.state, assembly::ComponentState::Ok) << is.message.toStdString();
        EXPECT_TRUE(is.fixed);
        for (const gp_Pnt& p : {gp_Pnt(0, 0, 0), gp_Pnt(10, 0, 0), gp_Pnt(0, 10, 5)}) {
            EXPECT_NEAR(placed(was, p).Distance(placed(is, p)), 0.0, 1e-6) << i;
        }
    }
    EXPECT_EQ(opened.components[1].file, opened.components[2].file);
    EXPECT_NE(opened.components[0].file, opened.components[1].file);

    // Again into the same folder: nothing is overwritten.
    const assembly::ImportedAssembly again =
        assembly::importStepAssembly(tree, QString::fromStdWString(step.wstring()), folder, Units{});
    ASSERT_TRUE(again.ok);
    for (const QString& file : again.files) {
        EXPECT_FALSE(made.files.contains(file));
    }

    // A mesh has every component in place.
    const kernel::ExportResult mesh = kernel::exportAssembly("pin in plate", whole.parts, whole.instances,
                                                             a.dir.filePath(QStringLiteral("a.stl")).toStdWString(),
                                                             kernel::ExportFormat::Stl);
    EXPECT_TRUE(mesh.ok) << mesh.error;
    EXPECT_GT(mesh.triangles, 50u);
}

// The pin in its plate, saved as an assembly file and used twice in another assembly.
struct NestedAssembly {
    PinInPlate inner;
    QString innerFile;
    AssemblyModel model;
    assembly::PartCache cache;

    NestedAssembly() {
        assembly::rebuild(inner.model, inner.cache, inner.dir.path()); // the pin goes into the plate
        innerFile = inner.dir.filePath(QStringLiteral("pin in plate.blasm"));
        EXPECT_TRUE(assembly::saveAssembly(inner.model, innerFile));
        model.components.push_back(componentOf(model, innerFile));
        model.components[0].fixed = true;
        model.components.push_back(componentOf(model, innerFile));
        model.components[1].placement.position = gp_XYZ(3, -4, 50);
        rebuild();
    }
    void rebuild() { assembly::rebuild(model, cache, inner.dir.path()); }
};

TEST(Assembly, SubAssembliesAreRigidPartsOfTheirOwn) {
    NestedAssembly a;
    for (const Component& c : a.model.components) {
        ASSERT_EQ(c.state, assembly::ComponentState::Ok) << c.message.toStdString();
        ASSERT_TRUE(c.assembly && c.part);
        EXPECT_TRUE(c.message.isEmpty()) << c.message.toStdString();
        EXPECT_EQ(c.part->bodies.size(), 2u);
    }
    EXPECT_EQ(a.model.components[0].part, a.model.components[1].part); // built once
    EXPECT_EQ(a.model.components[0].name, QStringLiteral("pin in plate<1>"));
    EXPECT_EQ(a.model.components[0].fileId, a.inner.model.fileId);

    // The second one stands on the first: its plate's bottom on the end of the first one's pin, the
    // pins in line.
    const doc::PartModel& part = *a.model.components[0].part;
    const gp_Pnt pinAt = gp_Pnt(0, 0, 0).Transformed(a.inner.model.components[1].placement.trsf());
    const MateRef pinEnd = faceRef(a.model.components[0], faceOf(part, flatAt(pinAt.Z() + 30.0, 1.0)));
    const MateRef bottom = faceRef(a.model.components[1], faceOf(part, flatAt(0.0, -1.0)));
    const MateRef hole = faceRef(a.model.components[0], faceOf(part, cylinder(5.0)));
    const MateRef hole2 = faceRef(a.model.components[1], faceOf(part, cylinder(5.0)));
    a.model.mates.push_back(mateOf(a.model, MateType::Coincident, pinEnd, bottom));
    assembly::orient(a.model, a.model.mates.back());
    a.model.mates.push_back(mateOf(a.model, MateType::Concentric, hole, hole2));
    assembly::orient(a.model, a.model.mates.back());
    a.rebuild();
    const auto expectMated = [](const AssemblyModel& m) {
        for (const Mate& mate : m.mates) {
            EXPECT_EQ(mate.state, MateState::Ok) << mate.message.toStdString();
            EXPECT_FALSE(mate.warning) << mate.message.toStdString();
        }
        EXPECT_EQ(m.components[1].freedom, 1); // it turns on the pins
    };
    expectMated(a.model);
    EXPECT_NEAR(a.model.components[1].placement.position.Z(), pinAt.Z() + 30.0, 1e-7);

    // Saved and opened again with nothing cached.
    const QString file = a.inner.dir.filePath(QStringLiteral("stack.blasm"));
    ASSERT_TRUE(assembly::saveAssembly(a.model, file));
    assembly::LoadedAssembly loaded = assembly::loadAssembly(file);
    ASSERT_TRUE(loaded.ok);
    assembly::PartCache fresh;
    assembly::rebuild(loaded.model, fresh, a.inner.dir.path(), file);
    expectMated(loaded.model);

    // Data taken from it goes through to the parts.
    const std::vector<assembly::BomItem> top = assembly::billOfMaterials(a.model);
    ASSERT_EQ(top.size(), 1u);
    EXPECT_TRUE(top[0].assembly);
    EXPECT_EQ(top[0].quantity, 2);
    const std::vector<assembly::BomItem> parts = assembly::billOfMaterials(a.model, assembly::BomKind::PartsOnly);
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_EQ(parts[0].quantity, 2);
    EXPECT_EQ(parts[1].quantity, 2);
    EXPECT_EQ(parts[0].components, (std::vector<QUuid>{a.model.components[0].id, a.model.components[1].id}));

    const assembly::AssemblyExport whole = assembly::exportOf(a.model, false);
    ASSERT_EQ(whole.parts.size(), 2u);
    ASSERT_EQ(whole.instances.size(), 4u);
    const gp_Pnt second = gp_Pnt(0, 0, 0).Transformed(whole.instances[3].at);
    const gp_Pnt expected = pinAt.Transformed(a.model.components[1].placement.trsf());
    EXPECT_LT(second.Distance(expected), 1e-9);
}

TEST(Assembly, SubAssembliesFollowTheirFiles) {
    NestedAssembly a;
    const std::shared_ptr<const doc::PartModel> before = a.model.components[0].part;
    a.rebuild();
    EXPECT_EQ(a.model.components[0].part, before); // nothing changed: nothing built again

    // A part inside it changed on disk: it is built again.
    const QDateTime later = QDateTime::currentDateTime().addSecs(5);
    savedPart(extrudedPart([](sketch::Sketch& s) { s.addCircle(0, 0, 5); }, 45.0), a.inner.pinFile);
    {
        QFile file(a.inner.pinFile);
        ASSERT_TRUE(file.open(QIODevice::ReadWrite));
        ASSERT_TRUE(file.setFileTime(later, QFileDevice::FileModificationTime));
    }
    a.rebuild();
    EXPECT_NE(a.model.components[0].part, before);
    const assembly::MassSummary m = assembly::massOf(a.model);
    EXPECT_EQ(m.components, 2);
    EXPECT_NEAR(m.volume, 2.0 * ((40.0 * 30.0 - std::numbers::pi * 25.0) * 10.0 + std::numbers::pi * 25.0 * 45.0), 1e-3);
    EXPECT_FALSE(m.weighed());
    EXPECT_EQ(m.weightless.size(), 2);

    // A part inside it gone: the rest still shows, and the component says so.
    ASSERT_TRUE(QFile::remove(a.inner.pinFile));
    a.rebuild();
    EXPECT_EQ(a.model.components[0].state, assembly::ComponentState::Ok);
    EXPECT_EQ(a.model.components[0].part->bodies.size(), 1u);
    EXPECT_FALSE(a.model.components[0].message.isEmpty());
}

TEST(Assembly, AssembliesDoNotGoIntoThemselves) {
    NestedAssembly a;
    // The outer assembly's file used in itself.
    const QString file = a.inner.dir.filePath(QStringLiteral("outer.blasm"));
    AssemblyModel outer = a.model;
    outer.components.push_back(componentOf(outer, file));
    ASSERT_TRUE(assembly::saveAssembly(outer, file));
    assembly::rebuild(outer, a.cache, a.inner.dir.path(), file);
    EXPECT_EQ(outer.components[0].state, assembly::ComponentState::Ok);
    EXPECT_EQ(outer.components[2].state, assembly::ComponentState::Failed);
    EXPECT_FALSE(outer.components[2].message.isEmpty());

    // And round a corner: the inner one uses the outer one, which uses the inner one.
    AssemblyModel inner = a.inner.model;
    inner.components.push_back(componentOf(inner, file));
    ASSERT_TRUE(assembly::saveAssembly(inner, a.innerFile));
    assembly::PartCache cache;
    assembly::LoadedAssembly loaded = assembly::loadAssembly(file);
    ASSERT_TRUE(loaded.ok);
    assembly::rebuild(loaded.model, cache, a.inner.dir.path(), file);
    EXPECT_EQ(loaded.model.components[0].state, assembly::ComponentState::Ok);
    EXPECT_FALSE(loaded.model.components[0].message.isEmpty()); // without the part that would go round
    EXPECT_EQ(loaded.model.components[2].state, assembly::ComponentState::Failed);
    assembly::rebuild(loaded.model, cache, a.inner.dir.path(), file); // and again, with what is cached
    EXPECT_EQ(loaded.model.components[0].part->bodies.size(), 2u);
}

TEST(Assembly, CrashedSessionsGiveAssembliesBack) {
    PinInPlate a;
    QTemporaryDir root;
    doc::AutosaveSession crashed(root.path());
    const auto save = [&a](const QString& path, QString* error) { return assembly::saveAssembly(a.model, path, error); };
    ASSERT_TRUE(crashed.write(QUuid::createUuid(), QLatin1String(assembly::kAssemblyExtension), save,
                              QStringLiteral("Assembly1"), {}, 1));
    crashed.leaveForRecovery();

    doc::AutosaveSession next(root.path());
    const std::vector<doc::RecoverableDocument> found = next.findRecoverable();
    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].title, QStringLiteral("Assembly1"));
    EXPECT_TRUE(found[0].file.endsWith(QStringLiteral(".blasm")));
    assembly::LoadedAssembly loaded = assembly::loadAssembly(found[0].file);
    ASSERT_TRUE(loaded.ok);
    assembly::PartCache cache;
    assembly::rebuild(loaded.model, cache); // the parts are found from the autosave folder too
    ASSERT_EQ(loaded.model.components.size(), 2u);
    expectPinSeated(loaded.model.components[1]);
    next.discard(found[0]);
    EXPECT_FALSE(QFileInfo::exists(found[0].file));
}

namespace {

struct UrdfJoint {
    QString type, parent, child;
    std::array<double, 3> xyz{}, rpy{}, axis{};
    double lower = 0.0, upper = 0.0;
};

std::array<double, 3> tripleOf(const QString& text) {
    const QStringList parts = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return {parts.value(0).toDouble(), parts.value(1).toDouble(), parts.value(2).toDouble()};
}

// The joints of a URDF file by child link, and the links' masses.
std::map<QString, UrdfJoint> urdfJoints(const QString& path, std::map<QString, double>* masses = nullptr) {
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::ReadOnly));
    QXmlStreamReader xml(&file);
    std::map<QString, UrdfJoint> out;
    UrdfJoint joint;
    QString link;
    bool inJoint = false;
    while (!xml.atEnd()) {
        xml.readNext();
        const QString name = xml.name().toString();
        const QXmlStreamAttributes at = xml.attributes();
        if (xml.isStartElement()) {
            if (name == QLatin1String("joint")) {
                joint = {};
                joint.type = at.value(QLatin1String("type")).toString();
                inJoint = true;
            } else if (name == QLatin1String("link") && !inJoint) {
                link = at.value(QLatin1String("name")).toString();
            } else if (name == QLatin1String("mass") && masses) {
                (*masses)[link] = at.value(QLatin1String("value")).toDouble();
            } else if (inJoint && name == QLatin1String("parent")) {
                joint.parent = at.value(QLatin1String("link")).toString();
            } else if (inJoint && name == QLatin1String("child")) {
                joint.child = at.value(QLatin1String("link")).toString();
            } else if (inJoint && name == QLatin1String("origin")) {
                joint.xyz = tripleOf(at.value(QLatin1String("xyz")).toString());
                joint.rpy = tripleOf(at.value(QLatin1String("rpy")).toString());
            } else if (inJoint && name == QLatin1String("axis")) {
                joint.axis = tripleOf(at.value(QLatin1String("xyz")).toString());
            } else if (inJoint && name == QLatin1String("limit")) {
                joint.lower = at.value(QLatin1String("lower")).toDouble();
                joint.upper = at.value(QLatin1String("upper")).toDouble();
            }
        } else if (xml.isEndElement() && name == QLatin1String("joint")) {
            out[joint.child] = joint;
            inJoint = false;
        }
    }
    EXPECT_FALSE(xml.hasError()) << xml.errorString().toStdString();
    return out;
}

} // namespace

TEST(Assembly, UrdfHasLinksAndTheJointsTheMatesLeave) {
    PinInPlate a;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    const QString path = a.dir.filePath(QStringLiteral("robot.urdf"));
    assembly::UrdfResult r = assembly::exportUrdf(a.model, QStringLiteral("Pin in plate"), path);
    ASSERT_TRUE(r.ok) << r.error.toStdString();
    EXPECT_EQ(r.links, 3); // base_link, the plate and the pin
    EXPECT_EQ(r.joints, 2);
    EXPECT_EQ(r.moving, 1);
    EXPECT_TRUE(QFile::exists(a.dir.filePath(QStringLiteral("robot_meshes/plate.stl"))));
    EXPECT_TRUE(QFile::exists(a.dir.filePath(QStringLiteral("robot_meshes/pin.stl"))));
    EXPECT_TRUE(r.notes.join(QLatin1Char('\n')).contains(QStringLiteral("no material"))) << r.notes.join(QLatin1Char('\n')).toStdString();

    std::map<QString, double> masses;
    std::map<QString, UrdfJoint> joints = urdfJoints(path, &masses);
    ASSERT_EQ(joints.size(), 2u);
    const UrdfJoint& plate = joints[QStringLiteral("plate_1")];
    EXPECT_EQ(plate.type, QStringLiteral("fixed"));
    EXPECT_EQ(plate.parent, QStringLiteral("base_link"));
    const UrdfJoint& pin = joints[QStringLiteral("pin_1")];
    EXPECT_EQ(pin.type, QStringLiteral("continuous")); // the pin turns in its hole
    EXPECT_EQ(pin.parent, QStringLiteral("plate_1"));
    // Its frame is on the hole's axis, in metres; the axis is the pin's own Z.
    EXPECT_NEAR(pin.xyz[0], 0.020, 1e-9);
    EXPECT_NEAR(pin.xyz[1], 0.015, 1e-9);
    EXPECT_NEAR(std::abs(pin.axis[2]), 1.0, 1e-9);
    // The turn written as roll, pitch and yaw is the pin's own.
    gp_Quaternion rpy;
    rpy.SetEulerAngles(gp_Extrinsic_XYZ, pin.rpy[0], pin.rpy[1], pin.rpy[2]);
    const gp_Dir up = gp_Dir(0, 0, 1).Transformed([&] {
        gp_Trsf t;
        t.SetRotation(rpy);
        return t;
    }());
    EXPECT_TRUE(up.IsEqual(placed(a.model.components[1], gp_Dir(0, 0, 1)), 1e-9));
    EXPECT_NEAR(masses[QStringLiteral("pin_1")], std::numbers::pi * 25 * 30 / 1e6, 1e-9); // 1 g/cm³, in kg

    // Without the seat it could slide as well as turn: URDF has no joint for that.
    a.model.mates.pop_back();
    r = assembly::exportUrdf(a.model, QStringLiteral("Pin in plate"), path);
    ASSERT_TRUE(r.ok) << r.error.toStdString();
    EXPECT_EQ(urdfJoints(path)[QStringLiteral("pin_1")].type, QStringLiteral("fixed"));
    EXPECT_TRUE(r.notes.join(QLatin1Char('\n')).contains(QStringLiteral("pin<1>: its mates leave 2 degree")))
        << r.notes.join(QLatin1Char('\n')).toStdString();

    // With none it floats.
    a.model.mates.clear();
    r = assembly::exportUrdf(a.model, QStringLiteral("Pin in plate"), path);
    ASSERT_TRUE(r.ok) << r.error.toStdString();
    joints = urdfJoints(path);
    EXPECT_EQ(joints[QStringLiteral("pin_1")].type, QStringLiteral("floating"));
    EXPECT_EQ(joints[QStringLiteral("pin_1")].parent, QStringLiteral("base_link"));
}

// A hinge with limits is a revolute joint with them, counted from where the pin is now.
TEST(Assembly, HingeLimitsHoldAndAreKeptAndExported) {
    PinInPlate a;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    Mate& axis = a.model.mates[0];
    axis.type = MateType::Hinge;
    axis.limited = true;
    axis.minimum = -30.0;
    axis.maximum = 60.0;
    assembly::lockWhereTheyAre(a.model, axis);
    assembly::solve(a.model);
    EXPECT_EQ(a.model.mates[0].state, assembly::MateState::Ok) << a.model.mates[0].message.toStdString();
    EXPECT_EQ(a.model.components[1].freedom, 1);
    EXPECT_NEAR(*assembly::measured(a.model, a.model.mates[0]), 0.0, 1e-9);

    // Pulled round by a point off its axis: it stops at a limit, whichever way it is pulled.
    const gp_Pnt grip(5, 0, 30); // on the pin's rim
    const auto pull = [&](double degrees) {
        for (int i = 0; i < 12; ++i) {
            const gp_Pnt now = placed(a.model.components[1], grip);
            gp_Trsf step;
            step.SetRotation(gp_Ax1(gp_Pnt(20, 15, 0), gp::DZ()), degrees / 12.0 * std::numbers::pi / 180.0);
            assembly::solve(a.model, assembly::Drag{a.model.components[1].id, grip, now.Transformed(step)});
        }
        return *assembly::measured(a.model, a.model.mates[0]);
    };
    const double one = pull(120.0), other = pull(-240.0);
    EXPECT_NEAR(std::max(one, other), 60.0, 1e-6);
    EXPECT_NEAR(std::min(one, other), -30.0, 1e-6);
    expectPinSeated(a.model.components[1]);
    pull(30.0 * (one > other ? 1.0 : -1.0)); // back inside: free again
    const double inside = *assembly::measured(a.model, a.model.mates[0]);
    EXPECT_GT(inside, -30.0 + 1.0);
    EXPECT_LT(inside, 60.0 - 1.0);

    // Saved and opened again, it keeps its limits and where it counts from.
    const QString file = a.dir.filePath(QStringLiteral("hinge.blasm"));
    ASSERT_TRUE(assembly::saveAssembly(a.model, file));
    assembly::LoadedAssembly loaded = assembly::loadAssembly(file);
    ASSERT_TRUE(loaded.ok);
    assembly::rebuild(loaded.model, a.cache, a.dir.path());
    const Mate& back = loaded.model.mates[0];
    EXPECT_EQ(back.type, MateType::Hinge);
    EXPECT_TRUE(back.limited);
    EXPECT_EQ(back.minimum, -30.0);
    EXPECT_EQ(back.maximum, 60.0);
    EXPECT_NEAR(*assembly::measured(loaded.model, back), inside, 1e-6);
    EXPECT_TRUE(assembly::sameInput(loaded.model, a.model));

    // A revolute joint, its limits from where the pin is: together as wide as the hinge's.
    const QString path = a.dir.filePath(QStringLiteral("robot.urdf"));
    const assembly::UrdfResult r = assembly::exportUrdf(a.model, QStringLiteral("Hinge"), path);
    ASSERT_TRUE(r.ok) << r.error.toStdString();
    const UrdfJoint pin = urdfJoints(path)[QStringLiteral("pin_1")];
    EXPECT_EQ(pin.type, QStringLiteral("revolute"));
    EXPECT_NEAR(pin.upper - pin.lower, 90.0 * std::numbers::pi / 180.0, 1e-9);
    EXPECT_LT(pin.lower, 0.0);
    EXPECT_GT(pin.upper, 0.0);
    EXPECT_NEAR(std::min(-pin.lower, pin.upper), std::min(inside + 30.0, 60.0 - inside) * std::numbers::pi / 180.0, 1e-6);
}

TEST(Assembly, ComponentPatternsFollowWhatTheyCopyAndKeepTheirMates) {
    PinInPlate a;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    const QUuid pinId = a.model.components[1].id;
    const QUuid plateId = a.model.components[0].id;

    // Three pins in a row along the assembly's X (the Right plane's normal), 25 apart.
    assembly::ComponentPattern row;
    row.name = assembly::patternName(a.model);
    row.seeds = {pinId};
    row.direction = MateRef{.kind = MateRef::Kind::Plane, .plane = 2};
    row.count = 3;
    row.spacing = 25.0;
    a.model.patterns.push_back(row);
    // The plate four times round its hole, evenly.
    assembly::ComponentPattern round;
    round.name = assembly::patternName(a.model);
    round.kind = assembly::ComponentPattern::Kind::Circular;
    round.seeds = {plateId};
    round.direction = faceRef(a.model.components[0], faceOf(*a.model.components[0].part, cylinder(5)));
    round.count = 4;
    round.spacing = 0.0;
    a.model.patterns.push_back(round);
    // The plate mirrored about its own end face (x = 40).
    assembly::ComponentPattern mirror;
    mirror.name = assembly::patternName(a.model);
    mirror.kind = assembly::ComponentPattern::Kind::Mirror;
    mirror.seeds = {plateId};
    mirror.direction = faceRef(a.model.components[0], faceOf(*a.model.components[0].part, [](const TopoDS_Face& f) {
        const std::optional<gp_Pln> p = kernel::planeOfFace(f);
        return p && std::abs(p->Axis().Direction().X() - 1.0) < 1e-9 && std::abs(p->Location().X() - 40.0) < 1e-9;
    }));
    a.model.patterns.push_back(mirror);
    EXPECT_EQ(row.name.toStdString(), "ComponentPattern1");
    EXPECT_EQ(mirror.name.toStdString(), "ComponentPattern3");

    assembly::rebuild(a.model, a.cache, a.dir.path());
    for (const assembly::ComponentPattern& p : a.model.patterns) {
        EXPECT_TRUE(p.message.isEmpty()) << p.name.toStdString() << ": " << p.message.toStdString();
    }
    ASSERT_EQ(a.model.components.size(), 2u + 2u + 3u + 1u);
    std::vector<const Component*> pins, plates, mirrored;
    for (const Component& c : a.model.components) {
        if (c.pattern == row.id) {
            pins.push_back(&c);
        } else if (c.pattern == round.id) {
            plates.push_back(&c);
        } else if (c.pattern == mirror.id) {
            mirrored.push_back(&c);
        }
    }
    ASSERT_EQ(pins.size(), 2u);
    ASSERT_EQ(plates.size(), 3u);
    ASSERT_EQ(mirrored.size(), 1u);
    EXPECT_EQ(pins[0]->name.toStdString(), "pin<1> #2");
    EXPECT_TRUE(pins[0]->fixed);
    EXPECT_EQ(pins[0]->part, a.model.components[1].part); // the same part, not another
    // The copies stand where the pin does, 25 and 50 further along X.
    expectPinSeated(a.model.components[1]);
    for (int k = 1; k <= 2; ++k) {
        const gp_Pnt bottom = placed(*pins[k - 1], gp_Pnt(0, 0, 0));
        EXPECT_NEAR(bottom.X(), 20.0 + 25.0 * k, 1e-6);
        EXPECT_NEAR(bottom.Y(), 15.0, 1e-6);
        EXPECT_NEAR(bottom.Z(), 10.0, 1e-6);
    }
    // A quarter turn about the hole's axis (x 20, y 15) takes the plate's corner (0, 0) to (35, -5).
    const gp_Pnt corner = placed(*plates[0], gp_Pnt(0, 0, 0));
    EXPECT_NEAR(std::abs(corner.X() - 20.0), 15.0, 1e-6); // the axis may point up or down
    EXPECT_NEAR(std::abs(corner.Y() - 15.0), 20.0, 1e-6);
    EXPECT_NEAR(corner.Z(), 0.0, 1e-6);
    // The mirror image of the plate fills x 40 to 80, its hole at x 60: as the plate turned over.
    const gp_Pnt hole = placed(*mirrored[0], gp_Pnt(20, 15, 5));
    EXPECT_NEAR(hole.X(), 60.0, 1e-6);
    EXPECT_NEAR(hole.Y(), 15.0, 1e-6);
    EXPECT_NEAR(hole.Z(), 5.0, 1e-6);
    const gp_Pnt far = placed(*mirrored[0], gp_Pnt(0, 0, 0));
    EXPECT_NEAR(std::min(far.X(), 2 * 60.0 - far.X()), 40.0, 1e-6);

    const QUuid secondPin = pins[1]->id, firstPin = pins[0]->id, mirroredPlate = mirrored[0]->id; // the vector grows below

    // A free pin mated onto the second copy follows it; the copies follow the pin they copy.
    Component loose = componentOf(a.model, a.pinFile);
    loose.placement.position = gp_XYZ(-50, 0, 0);
    a.model.components.push_back(loose);
    assembly::rebuild(a.model, a.cache, a.dir.path());
    const Component* last = a.model.component(secondPin);
    ASSERT_NE(last, nullptr); // copies keep their ids through a rebuild
    const doc::PartModel& pinPart = *a.model.components[1].part;
    Mate onTop = mateOf(a.model, MateType::Coincident, faceRef(*a.model.component(loose.id), faceOf(pinPart, flatAt(0, -1))),
                        faceRef(*last, faceOf(pinPart, flatAt(30, 1))));
    assembly::orient(a.model, onTop);
    a.model.mates.push_back(onTop);
    Mate inLine = mateOf(a.model, MateType::Concentric, faceRef(*a.model.component(loose.id), faceOf(pinPart, cylinder(5))),
                         faceRef(*last, faceOf(pinPart, cylinder(5))));
    assembly::orient(a.model, inLine);
    a.model.mates.push_back(inLine);
    row.spacing = 30.0;
    a.model.pattern(row.id)->spacing = 30.0;
    assembly::rebuild(a.model, a.cache, a.dir.path());
    for (const Mate& m : a.model.mates) {
        EXPECT_EQ(m.state, MateState::Ok) << m.name.toStdString() << ": " << m.message.toStdString();
    }
    const gp_Pnt stacked = placed(*a.model.component(loose.id), gp_Pnt(0, 0, 0));
    EXPECT_NEAR(stacked.X(), 80.0, 1e-6);
    EXPECT_NEAR(stacked.Y(), 15.0, 1e-6);
    EXPECT_NEAR(stacked.Z(), 40.0, 1e-6);

    // Saved and opened, the patterns come back and make the same copies (the copies are not stored).
    const QString path = a.dir.filePath(QStringLiteral("patterns.blasm"));
    QString error;
    ASSERT_TRUE(assembly::saveAssembly(a.model, path, &error)) << error.toStdString();
    assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(loaded.model.components.size(), 3u);
    ASSERT_EQ(loaded.model.patterns.size(), 3u);
    for (size_t i = 0; i < 3; ++i) {
        EXPECT_TRUE(loaded.model.patterns[i].sameInput(a.model.patterns[i])) << i;
    }
    AssemblyModel reopened = loaded.model;
    assembly::rebuild(reopened, a.cache, a.dir.path());
    ASSERT_EQ(reopened.components.size(), a.model.components.size());
    for (const Mate& m : reopened.mates) {
        EXPECT_EQ(m.state, MateState::Ok) << m.name.toStdString() << ": " << m.message.toStdString();
    }
    EXPECT_NEAR(placed(*reopened.component(secondPin), gp_Pnt(0, 0, 0)).X(), 80.0, 1e-6);
    EXPECT_TRUE(assembly::sameInput(reopened, a.model));
    const gp_Pnt again = placed(*reopened.component(loose.id), gp_Pnt(0, 0, 0));
    EXPECT_NEAR(again.X(), 80.0, 1e-6);

    // Deleting the pin takes its pattern, its copies and the mates to them.
    EXPECT_EQ(assembly::deleteComponents(a.model, {pinId}), 4);
    EXPECT_EQ(a.model.patterns.size(), 2u);
    EXPECT_EQ(a.model.component(firstPin), nullptr);
    // A copy deleted on its own is left out; a mirror without its copy is nothing.
    EXPECT_EQ(assembly::deleteComponents(a.model, {mirroredPlate}), 0);
    EXPECT_EQ(a.model.component(mirroredPlate), nullptr);
    EXPECT_EQ(a.model.pattern(mirror.id), nullptr);
    EXPECT_EQ(a.model.patterns.size(), 1u);
}
