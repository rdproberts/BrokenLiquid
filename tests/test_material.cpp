// Materials and mass properties (PLAN.md 6.7): the kernel's mass, centre and inertia, the
// material library, mass units, and the part's material in the file and the undo history.

#include "core/Units.h"
#include "doc/Document.h"
#include "doc/Materials.h"
#include "doc/PartFile.h"
#include "kernel/ShapeInfo.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include <QDir>
#include <QSet>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <numbers>

using namespace bl;

TEST(MassProperties, Box) {
    // 10 x 20 x 30 mm of steel at 7.85 g/cm³.
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10, 20, 30).Shape();
    const kernel::MassProperties mp = kernel::massProperties(box, 7.85);
    ASSERT_TRUE(mp.hasVolume);
    const double mass = 6000.0 * 7.85e-3; // 47.1 g
    EXPECT_NEAR(mp.volume, 6000.0, 1e-6);
    EXPECT_NEAR(mp.area, 2 * (200 + 300 + 600), 1e-6);
    EXPECT_NEAR(mp.mass, mass, 1e-9);
    EXPECT_NEAR(mp.centre.X(), 5.0, 1e-9);
    EXPECT_NEAR(mp.centre.Y(), 10.0, 1e-9);
    EXPECT_NEAR(mp.centre.Z(), 15.0, 1e-9);
    // About the centre: Ixx = m (b² + c²) / 12 and so on, no products of inertia.
    EXPECT_NEAR(mp.inertia[0][0], mass * (400 + 900) / 12, 1e-6);
    EXPECT_NEAR(mp.inertia[1][1], mass * (100 + 900) / 12, 1e-6);
    EXPECT_NEAR(mp.inertia[2][2], mass * (100 + 400) / 12, 1e-6);
    EXPECT_NEAR(mp.inertia[0][1], 0.0, 1e-6);
    EXPECT_NEAR(mp.inertia[0][2], 0.0, 1e-6);
    EXPECT_NEAR(mp.inertia[1][2], 0.0, 1e-6);
    // Principal moments ascending, the smallest about the long (Z) side.
    EXPECT_NEAR(mp.principal[0], mass * 500 / 12, 1e-6);
    EXPECT_NEAR(mp.principal[1], mass * 1000 / 12, 1e-6);
    EXPECT_NEAR(mp.principal[2], mass * 1300 / 12, 1e-6);
    EXPECT_NEAR(std::abs(mp.axes[0].Z()), 1.0, 1e-9);
    EXPECT_NEAR(std::abs(mp.axes[2].X()), 1.0, 1e-9);
}

TEST(MassProperties, CylinderAndTwoBodies) {
    const double r = 5.0, h = 20.0;
    const TopoDS_Shape cylinder = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp::DZ()), r, h).Shape();
    const kernel::MassProperties mp = kernel::massProperties(cylinder, 1.0);
    const double mass = std::numbers::pi * r * r * h * 1e-3;
    EXPECT_NEAR(mp.mass, mass, 1e-6);
    EXPECT_NEAR(mp.centre.Z(), h / 2, 1e-6);
    EXPECT_NEAR(mp.inertia[2][2], mass * r * r / 2, 1e-4);
    EXPECT_NEAR(mp.inertia[0][0], mass * (3 * r * r + h * h) / 12, 1e-4);
    EXPECT_NEAR(mp.inertia[1][1], mp.inertia[0][0], 1e-4);

    // Two equal boxes side by side: the centre is between them, Iyy grows by the parallel axis term.
    BRep_Builder builder;
    TopoDS_Compound two;
    builder.MakeCompound(two);
    builder.Add(two, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10, 10, 10).Shape());
    builder.Add(two, BRepPrimAPI_MakeBox(gp_Pnt(20, 0, 0), 10, 10, 10).Shape());
    const kernel::MassProperties pair = kernel::massProperties(two, 1.0);
    const double each = 1.0; // 1000 mm³ at 1 g/cm³
    EXPECT_NEAR(pair.mass, 2 * each, 1e-9);
    EXPECT_NEAR(pair.centre.X(), 15.0, 1e-9);
    EXPECT_NEAR(pair.inertia[1][1], 2 * (each * 200 / 12 + each * 100), 1e-6);
    EXPECT_NEAR(pair.inertia[0][0], 2 * each * 200 / 12, 1e-6);

    // Products of inertia come negated (tensor form): boxes on the x = y diagonal give Ixy < 0.
    TopoDS_Compound diagonal;
    builder.MakeCompound(diagonal);
    builder.Add(diagonal, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10, 10, 10).Shape());
    builder.Add(diagonal, BRepPrimAPI_MakeBox(gp_Pnt(20, 20, 0), 10, 10, 10).Shape());
    const kernel::MassProperties diag = kernel::massProperties(diagonal, 1.0);
    EXPECT_NEAR(diag.inertia[0][1], -2 * each * 100, 1e-6);
    EXPECT_NEAR(diag.inertia[1][0], diag.inertia[0][1], 1e-9);
    EXPECT_NEAR(diag.inertia[0][2], 0.0, 1e-6);

    // The bounding box is the exact one, without tolerance padding.
    const kernel::ShapeStats stats = kernel::computeStats(two);
    EXPECT_NEAR(stats.bbox[0], 0.0, 1e-9);
    EXPECT_NEAR(stats.bbox[3], 30.0, 1e-9);
    EXPECT_NEAR(stats.bbox[5], 10.0, 1e-9);

    // No density: volume and centre, no mass.
    const kernel::MassProperties bare = kernel::massProperties(cylinder, 0.0);
    EXPECT_NEAR(bare.volume, std::numbers::pi * r * r * h, 1e-6);
    EXPECT_EQ(bare.mass, 0.0);
    EXPECT_NEAR(bare.centre.Z(), h / 2, 1e-6);
    EXPECT_FALSE(kernel::massProperties(TopoDS_Shape(), 1.0).hasVolume);
}

TEST(MassProperties, Units) {
    Units u; // mm, 2 decimals
    EXPECT_EQ(units::formatMass(47.1, u), "47.10 g");
    EXPECT_EQ(units::formatDensity(7.85, u), "7.85 g/cm\xC2\xB3");
    EXPECT_EQ(units::formatInertia(5102.5, u), "5102.50 g\xC2\xB7mm\xC2\xB2");
    u.system = UnitSystem::Centimetre;
    EXPECT_EQ(units::formatInertia(5103.0, u), "51.03 g\xC2\xB7" "cm\xC2\xB2");
    u.system = UnitSystem::Metre;
    EXPECT_EQ(units::formatMass(1500.0, u), "1.50 kg");
    EXPECT_EQ(units::formatDensity(7.85, u), "7850.00 kg/m\xC2\xB3");
    u.decimals = 6;
    EXPECT_EQ(units::formatInertia(1e6, u), "0.001000 kg\xC2\xB7m\xC2\xB2");
    u = Units{};
    u.system = UnitSystem::Inch;
    EXPECT_EQ(units::formatMass(453.59237, u), "1.00 lb");
    EXPECT_EQ(units::formatDensity(7.85, u), "0.2836 lb/in\xC2\xB3");
}

TEST(Materials, Library) {
    const std::vector<doc::MaterialInfo> library = doc::materialLibrary();
    ASSERT_GE(library.size(), 15u);
    QSet<QString> names;
    bool aluminium = false;
    for (const doc::MaterialInfo& m : library) {
        EXPECT_GT(m.density, 0.0) << m.name.toStdString();
        EXPECT_FALSE(m.group.isEmpty());
        EXPECT_FALSE(names.contains(m.name)) << m.name.toStdString();
        names.insert(m.name);
        if (m.name == QStringLiteral("Aluminium 6061")) {
            aluminium = true;
            EXPECT_DOUBLE_EQ(m.density, 2.70);
        }
    }
    EXPECT_TRUE(aluminium);
}

TEST(Materials, SavesLoadsAndUndoes) {
    doc::PartModel m;
    m.material = {QStringLiteral("Brass"), 8.5};
    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath(QStringLiteral("material.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(m, file, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_TRUE(loaded.model.material == m.material);

    // No material: nothing saved, nothing loaded.
    m.material = {};
    ASSERT_TRUE(doc::savePart(m, file, &error)) << error.toStdString();
    loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok);
    EXPECT_FALSE(loaded.model.material.isSet());

    // Picking a material is one undoable step; picking the same one again is none.
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"));
    d.transact(QStringLiteral("Material"), [](doc::PartModel& p) {
        p.material = {QStringLiteral("PLA"), 1.24};
        return true;
    });
    EXPECT_TRUE(d.canUndo());
    d.transact(QStringLiteral("Material"), [](doc::PartModel& p) {
        p.material = {QStringLiteral("PLA"), 1.24};
        return true;
    });
    d.undo();
    EXPECT_FALSE(d.model().material.isSet());
    EXPECT_FALSE(d.canUndo());
}
