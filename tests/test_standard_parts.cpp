// Standard parts (PLAN.md 12.1): screws, nuts, washers, pins and bearings made from their standards'
// dimensions, sized for the hole they go in and mated into it.

#include "assembly/AssemblyModel.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/StandardParts.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepAdaptor_Surface.hxx>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cmath>
#include <gtest/gtest.h>
#include <numbers>

using namespace bl;
using assembly::StandardKind;
using assembly::StandardPart;

namespace {

kernel::ShapeStats statsOf(const doc::PartModel& m) {
    EXPECT_EQ(m.bodies.size(), 1u);
    return m.bodies.empty() ? kernel::ShapeStats{} : kernel::computeStats(m.bodies.front().shape);
}

} // namespace

TEST(StandardParts, EverySizeIsOneValidSolidOfItsSize) {
    for (const assembly::StandardFamily& f : assembly::standardFamilies()) {
        for (const QString& size : f.sizes) {
            const std::vector<double> lengths = f.lengths(size);
            EXPECT_EQ(lengths.empty(), !f.hasLength()) << f.id.toStdString() << " " << size.toStdString();
            const double length = lengths.empty() ? 0.0 : lengths[lengths.size() / 2];
            QString error;
            const std::optional<doc::PartModel> m =
                assembly::standardPart(StandardPart{f.id, size, length}, &error);
            ASSERT_TRUE(m) << f.id.toStdString() << " " << size.toStdString() << ": " << error.toStdString();
            const kernel::ShapeStats s = statsOf(*m);
            const std::string what =
                assembly::standardPartName(StandardPart{f.id, size, length}).toStdString();
            EXPECT_EQ(s.solids, 1) << what;
            EXPECT_TRUE(s.valid) << what;
            EXPECT_GT(s.volume, 0.0) << what;
            const double d = f.diameter(size);
            // Round about Z, as wide as its diameter or more.
            EXPECT_NEAR(s.bbox[0] + s.bbox[3], 0.0, 1e-6) << what;
            EXPECT_GE(s.bbox[3] - s.bbox[0], d - 1e-6) << what;
            const double height = s.bbox[5] - s.bbox[2];
            switch (f.kind) {
            case StandardKind::HexBolt:
            case StandardKind::SocketScrew:
                EXPECT_NEAR(s.bbox[5], 0.0, 1e-6) << what; // the head's top at the origin
                EXPECT_GT(height, length) << what;         // the head above the length
                break;
            case StandardKind::CountersunkScrew:
            case StandardKind::DowelPin:
                EXPECT_NEAR(s.bbox[5], 0.0, 1e-6) << what;
                EXPECT_NEAR(height, length, 1e-6) << what; // overall
                break;
            default:
                EXPECT_NEAR(s.bbox[2], 0.0, 1e-6) << what; // standing on the XY plane
            }
            EXPECT_FALSE(m->material.name.isEmpty()) << what;
            ASSERT_EQ(m->properties.size(), 2u);
            EXPECT_EQ(m->properties[0].value.toStdString(), what);
        }
    }
}

TEST(StandardParts, NamesSizesAndLengths) {
    EXPECT_EQ(
        assembly::standardPartName({QStringLiteral("ISO 4762"), QStringLiteral("M6"), 20.0}).toStdString(),
        "ISO 4762 M6x20");
    EXPECT_EQ(assembly::standardPartName({QStringLiteral("ASME B18.3"), QStringLiteral("1/4-20"), 19.05})
                  .toStdString(),
              "ASME B18.3 1/4-20 x 3/4");
    EXPECT_EQ(assembly::standardPartName({QStringLiteral("ISO 4032"), QStringLiteral("M8")}).toStdString(),
              "ISO 4032 M8");
    // Found by id or by (part of) the name.
    ASSERT_NE(assembly::standardFamily(QStringLiteral("socket head")), nullptr);
    EXPECT_EQ(assembly::standardFamily(QStringLiteral("socket head"))->id.toStdString(), "ISO 4762");
    EXPECT_EQ(assembly::standardFamily(QStringLiteral("iso 7089"))->kind, StandardKind::Washer);
    EXPECT_EQ(assembly::standardFamily(QStringLiteral("rivet")), nullptr);

    const assembly::StandardFamily& screw = *assembly::standardFamily(QStringLiteral("ISO 4762"));
    const std::vector<double> m6 = screw.lengths(QStringLiteral("M6"));
    ASSERT_FALSE(m6.empty());
    EXPECT_EQ(m6.front(), 12.0);
    EXPECT_EQ(m6.back(), 60.0);
    EXPECT_EQ(assembly::lengthAtLeast(screw, QStringLiteral("M6"), 21.0), 25.0);
    EXPECT_EQ(assembly::lengthAtLeast(screw, QStringLiteral("M6"), 500.0), 60.0);
    // A clearance hole takes the largest screw through it, a tapped one its thread's.
    EXPECT_EQ(assembly::sizeForHole(screw, 6.6).value_or(QString()).toStdString(), "M6");
    EXPECT_EQ(assembly::sizeForHole(screw, 5.0, 6.0).value_or(QString()).toStdString(), "M6");
    EXPECT_FALSE(assembly::sizeForHole(screw, 2.0));
    EXPECT_EQ(assembly::sizeForHole(*assembly::standardFamily(QStringLiteral("ISO 7089")), 8.4)
                  .value_or(QString())
                  .toStdString(),
              "M8");
    EXPECT_EQ(assembly::sizeForHole(*assembly::standardFamily(QStringLiteral("ISO 15")), 22.0)
                  .value_or(QString())
                  .toStdString(),
              "608");
    EXPECT_EQ(assembly::sizeForHole(*assembly::standardFamily(QStringLiteral("ISO 8734")), 6.0)
                  .value_or(QString())
                  .toStdString(),
              "6");

    // What cannot be made says why.
    QString error;
    EXPECT_FALSE(assembly::standardPart({QStringLiteral("ISO 4762"), QStringLiteral("M7"), 20.0}, &error));
    EXPECT_TRUE(error.contains(QStringLiteral("M6"))) << error.toStdString();
    EXPECT_FALSE(assembly::standardPart({QStringLiteral("ISO 4762"), QStringLiteral("M6"), 0.0}, &error));
    EXPECT_FALSE(assembly::standardPart({QStringLiteral("ISO 10642"), QStringLiteral("M6"), 4.0}, &error));
}

TEST(StandardParts, AScrewHasTheVolumeOfItsShapes) {
    // ISO 4762 M6x20: a head 10 across and 6 high with a 0.75 mm 45° edge, a socket 5 across flats
    // and 3 deep, and a shank 6 across and 20 long with a 0.7 mm chamfer at its tip.
    const std::optional<doc::PartModel> m =
        assembly::standardPart({QStringLiteral("ISO 4762"), QStringLiteral("M6"), 20.0});
    ASSERT_TRUE(m);
    const double pi = std::numbers::pi;
    const double e = 0.75, c = 0.7;
    // A chamfer's ring: a right triangle of legs `leg` turned at a radius of `r - leg / 3` (Pappus).
    const auto ring = [pi](double r, double leg) { return pi * leg * leg * (r - leg / 3.0); };
    const double head = pi * 25.0 * 6.0 - ring(5.0, e);
    const double socket = std::sqrt(3.0) / 2.0 * 25.0 * 3.0;
    const double shank = pi * 9.0 * 20.0 - ring(3.0, c);
    EXPECT_NEAR(statsOf(*m).volume, head - socket + shank, 1e-6 * (head + shank));
}

TEST(StandardParts, FilesAreMadeOnceAndAModelledThreadBuilds) {
    QTemporaryDir dir;
    const StandardPart nut{QStringLiteral("ISO 4032"), QStringLiteral("M8")};
    QString error;
    const QString path = assembly::standardPartFile(nut, dir.path(), &error);
    ASSERT_FALSE(path.isEmpty()) << error.toStdString();
    EXPECT_EQ(QFileInfo(path).fileName().toStdString(), "ISO 4032 M8.blpart");
    const QDateTime made = QFileInfo(path).lastModified();
    EXPECT_EQ(assembly::standardPartFile(nut, dir.path()), path);
    EXPECT_EQ(QFileInfo(path).lastModified(), made);
    const doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    // Inch names with slashes and numbers make good file names.
    const QString inch = assembly::standardPartFile(
        {QStringLiteral("ASME B18.3"), QStringLiteral("#10-24"), 12.7}, dir.path(), &error);
    EXPECT_EQ(QFileInfo(inch).fileName().toStdString(), "ASME B18.3 No10-24 x 1_2.blpart")
        << error.toStdString();

    StandardPart threaded{QStringLiteral("ISO 4762"), QStringLiteral("M5"), 10.0, true};
    const std::optional<doc::PartModel> m = assembly::standardPart(threaded, &error);
    ASSERT_TRUE(m) << error.toStdString();
    EXPECT_EQ(m->features.back().type, doc::FeatureType::Thread);
    EXPECT_EQ(m->features.back().state, doc::FeatureState::Ok) << m->features.back().message.toStdString();
    const std::optional<doc::PartModel> plain =
        assembly::standardPart({QStringLiteral("ISO 4762"), QStringLiteral("M5"), 10.0});
    EXPECT_LT(statsOf(*m).volume, statsOf(*plain).volume); // the thread's groove is cut in
    EXPECT_EQ(assembly::standardPartName(threaded).toStdString(), "ISO 4762 M5x10 (thread)");
}

TEST(StandardParts, ScrewAndNutGoInAHoleFromEitherEnd) {
    // A 40 x 30 x 10 plate with a 10.5 mm hole through it at (20, 15).
    QTemporaryDir dir;
    doc::PartModel plate;
    {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch1");
        s.plane = doc::standardPlane(0);
        sketch::addRectangle(s.sketch, sketch::P2{0, 0}, sketch::P2{40, 30});
        s.sketch.addCircle(20, 15, 5.25);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        plate.features.push_back(entry);
        doc::Feature extrude;
        extrude.type = doc::FeatureType::Extrude;
        extrude.name = QStringLiteral("Extrude1");
        extrude.body = QUuid::createUuid();
        extrude.extrude.sketch = s.id;
        extrude.extrude.depth = 10.0;
        plate.features.push_back(extrude);
        plate.sketches.push_back(std::move(s));
    }
    const QString plateFile = dir.filePath(QStringLiteral("plate.blpart"));
    ASSERT_TRUE(doc::savePart(plate, plateFile));
    assembly::AssemblyModel model;
    assembly::Component base;
    base.file = plateFile;
    base.name = QStringLiteral("plate<1>");
    base.fixed = true;
    model.components.push_back(base);
    assembly::PartCache cache;
    assembly::rebuild(model, cache, dir.path());
    const doc::PartModel& built = *model.components[0].part;
    std::optional<kernel::FaceRef> holeFace;
    for (const auto& [f, name] : built.bodies.front().named.faces) {
        BRepAdaptor_Surface s(f);
        if (s.GetType() == GeomAbs_Cylinder) {
            holeFace = kernel::referenceTo(built.bodies.front().named, f);
        }
    }
    ASSERT_TRUE(holeFace);
    const assembly::MateRef picked{
        .kind = assembly::MateRef::Kind::Face, .component = base.id, .face = *holeFace};

    // From the top: the hole's 10.5 mm, 10 deep, seated on the top face.
    QString error;
    const std::optional<assembly::HoleFit> top = assembly::holeAt(model, picked, std::nullopt, &error);
    ASSERT_TRUE(top) << error.toStdString();
    EXPECT_NEAR(top->diameter, 10.5, 1e-9);
    EXPECT_NEAR(top->depth, 10.0, 1e-9);
    EXPECT_EQ(top->tapped, 0.0);
    EXPECT_TRUE(top->seat.has_value());
    EXPECT_TRUE(top->axis.Location().IsEqual(gp_Pnt(20, 15, 10), 1e-9));
    EXPECT_TRUE(top->axis.Direction().IsEqual(gp::DZ(), 1e-9));

    // An M10 socket screw long enough for a nut: 10 + 10 is 20.
    const assembly::StandardFamily& screws = *assembly::standardFamily(QStringLiteral("ISO 4762"));
    const std::optional<StandardPart> screw = assembly::partForHole(screws, *top);
    ASSERT_TRUE(screw);
    EXPECT_EQ(assembly::standardPartName(*screw).toStdString(), "ISO 4762 M10x20");
    const QString folder = dir.filePath(QStringLiteral("Standard Parts"));
    const auto insert = [&](const StandardPart& what, const assembly::StandardFamily& family,
                            const assembly::HoleFit& hole) {
        const QString file = assembly::standardPartFile(what, folder, &error);
        EXPECT_FALSE(file.isEmpty()) << error.toStdString();
        assembly::Component c;
        c.file = file;
        c.name = assembly::componentName(model, file);
        model.components.push_back(c);
        assembly::fitInHole(model, c.id, doc::loadPart(file).model, family, hole);
        return c.id;
    };
    const QUuid screwId = insert(*screw, screws, *top);

    // From below, near (20, 15, -3): a nut on the bottom face.
    const std::optional<assembly::HoleFit> bottom = assembly::holeAt(model, picked, gp_Pnt(20, 15, -3));
    ASSERT_TRUE(bottom);
    EXPECT_TRUE(bottom->axis.Location().IsEqual(gp_Pnt(20, 15, 0), 1e-9));
    EXPECT_TRUE(bottom->axis.Direction().IsEqual(-gp::DZ(), 1e-9));
    const assembly::StandardFamily& nuts = *assembly::standardFamily(QStringLiteral("ISO 4032"));
    const std::optional<StandardPart> nut = assembly::partForHole(nuts, *bottom);
    ASSERT_TRUE(nut);
    EXPECT_EQ(nut->size.toStdString(), "M10");
    const QUuid nutId = insert(*nut, nuts, *bottom);

    assembly::rebuild(model, cache, dir.path());
    ASSERT_EQ(model.mates.size(), 4u);
    for (const assembly::Mate& m : model.mates) {
        EXPECT_EQ(m.state, assembly::MateState::Ok)
            << m.name.toStdString() << ": " << m.message.toStdString();
    }
    // The screw's head on the top face (its top 10 above it), its axis on the hole's, pointing up.
    const gp_Trsf s = model.component(screwId)->placement.trsf();
    EXPECT_TRUE(gp_Pnt(0, 0, 0).Transformed(s).IsEqual(gp_Pnt(20, 15, 20), 1e-6));
    EXPECT_TRUE(
        gp_Pnt(0, 0, -30).Transformed(s).IsEqual(gp_Pnt(20, 15, -10), 1e-6)); // its tip, below the plate
    // The nut against the bottom face, going down.
    const gp_Trsf n = model.component(nutId)->placement.trsf();
    EXPECT_TRUE(gp_Pnt(0, 0, 0).Transformed(n).IsEqual(gp_Pnt(20, 15, 0), 1e-6));
    EXPECT_NEAR(gp_Pnt(0, 0, 8.4).Transformed(n).Z(), -8.4, 1e-6);
    EXPECT_EQ(model.components.size(), 3u);

    // Not a hole: the plate's flat top.
    std::optional<kernel::FaceRef> flat;
    for (const auto& [f, name] : built.bodies.front().named.faces) {
        if (kernel::planeOfFace(f)) {
            flat = kernel::referenceTo(built.bodies.front().named, f);
        }
    }
    EXPECT_FALSE(
        assembly::holeAt(model, {.kind = assembly::MateRef::Kind::Face, .component = base.id, .face = *flat},
                         std::nullopt, &error));
    EXPECT_FALSE(error.isEmpty());
}
