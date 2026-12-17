#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Export.h"
#include "kernel/Features.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl;
using Kind = kernel::FaceEditKind;

TEST(FaceEdit, ImportBenchmark) {
    auto m = bench::editedImport();
    doc::rebuild(m);
    for (const auto& f : m.features) {
        EXPECT_EQ(f.state, doc::FeatureState::Ok) << f.message.toStdString();
    }
    ASSERT_TRUE(bench::allBuilt(m));
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, 42 * 32 * 12, 1e-5);
}

TEST(FaceEdit, InclinedPlaneAndRotation) {
    BRepPrimAPI_MakeBox box(30, 20, 10);
    const auto block = kernel::namedImport(box.Shape(), "Block");
    kernel::FaceChange edit;
    edit.kind = Kind::Replace;
    edit.replacement = BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 8), gp_Dir(-0.2, 0, 1)),
                                               -100, 100, -100, 100).Face();
    const auto top = box.TopFace();
    const auto slope = kernel::editFaces(block, {top}, edit, "Slope");
    auto s = kernel::computeStats(slope.shape);
    EXPECT_NEAR(s.volume, 30 * 20 * 11, 1e-5);
    EXPECT_NEAR(s.bbox[5], 14, 1e-5);
    edit.kind = Kind::Move;
    edit.motion.SetRotation(gp_Ax1(gp_Pnt(0, 0, 10), gp_Dir(0, 1, 0)), -std::atan(.2));
    const auto rotated = kernel::editFaces(block, {top}, edit, "Rotate");
    EXPECT_NEAR(kernel::computeStats(rotated.shape).volume, 30 * 20 * 13, 1e-5);
    edit.kind = Kind::Push;
    edit.distance = -11;
    EXPECT_THROW(kernel::editFaces(block, {top}, edit, "Invalid"), std::runtime_error);
}

TEST(FaceEdit, HealStepHoleAndRound) {
    const auto stock = BRepPrimAPI_MakeBox(40, 30, 10).Shape();
    const auto cylinder = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 15, -1), gp_Dir(0, 0, 1)), 3, 12).Shape();
    const auto drilled = kernel::namedImport(BRepAlgoAPI_Cut(stock, cylinder).Shape(), "Drilled");
    TopoDS_Edge edge;
    for (TopExp_Explorer it(drilled.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto e = TopoDS::Edge(it.Current());
        if (kernel::edgeSignatureOf(e).middle.Distance(gp_Pnt(0, 0, 5)) < 1e-6) {
            edge = e;
        }
    }
    ASSERT_FALSE(edge.IsNull());
    const auto rounded = kernel::fillet(drilled, {edge}, 2, "Round");
    ASSERT_FALSE(rounded.isNull());
    QTemporaryDir folder;
    const auto file = folder.filePath(QStringLiteral("detail.step")).toStdWString();
    std::string why;
    ASSERT_TRUE(kernel::exportStep(rounded.shape, file, &why)) << why;
    const auto imported = kernel::importStep(file);
    ASSERT_TRUE(imported.ok);
    ASSERT_EQ(imported.roots.size(), 1u);
    doc::PartModel m;
    doc::addImport(m, imported.roots.front().shape, QStringLiteral("Detail"), QStringLiteral("detail.step"));
    doc::rebuild(m);
    for (double radius : {3., 2.}) {
        auto& f = m.features.emplace_back();
        f.type = doc::FeatureType::FaceEdit;
        f.faceEdit.kind = Kind::Delete;
        const auto& body = m.bodies.front().named;
        for (const auto& [face, name] : body.faces) {
            const BRepAdaptor_Surface s(face);
            if (s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - radius) < 1e-6) {
                f.faceEdit.faces.push_back(kernel::referenceTo(body, face));
            }
        }
        ASSERT_EQ(f.faceEdit.faces.size(), 1u);
        doc::rebuild(m);
        ASSERT_TRUE(bench::allBuilt(m)) << f.message.toStdString();
        const auto stats = kernel::computeStats(m.bodies.front().shape);
        EXPECT_TRUE(stats.valid);
        EXPECT_NEAR(stats.volume, 12000 - (radius == 3 ? 10 * (4 - std::numbers::pi) : 0), 1e-5);
    }
}

TEST(FaceEdit, RoundFollowsPushAfterOpenAndUndo) {
    auto m = bench::editedImport();
    m.features.resize(2);
    doc::rebuild(m);
    ASSERT_TRUE(bench::allBuilt(m));
    const auto& b = m.bodies.front().named;
    const auto moved = b.find(m.features.back().faceEdit.faces.front().name);
    ASSERT_EQ(moved.size(), 1u);
    const auto edge = TopoDS::Edge(TopExp_Explorer(moved.front(), TopAbs_EDGE).Current());
    auto& round = m.features.emplace_back();
    round.type = doc::FeatureType::Fillet;
    round.fillet.radius = 2;
    round.fillet.edges.push_back(kernel::edgeReferenceTo(b, edge));
    doc::rebuild(m);
    ASSERT_TRUE(bench::allBuilt(m));
    QTemporaryDir folder;
    const auto file = folder.filePath(QStringLiteral("edited.blpart"));
    ASSERT_TRUE(doc::savePart(m, file));
    auto opened = doc::loadPart(file);
    ASSERT_TRUE(opened.ok);
    doc::Document d(doc::DocumentType::Part, file, std::move(opened.model));
    const auto volume = [&] { return kernel::computeStats(d.model().bodies.front().shape).volume; };
    const double before = volume();
    ASSERT_TRUE(d.transact(QStringLiteral("Distance"), [](doc::PartModel& next) {
        next.features[1].faceEdit.distance = 5;
        return true;
    }));
    EXPECT_TRUE(bench::allBuilt(d.model()));
    EXPECT_GT(volume(), before);
    d.undo();
    EXPECT_NEAR(volume(), before, 1e-5);
}
