#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "kernel/Analysis.h"
#include "kernel/Features.h"
#include "kernel/Measure.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

using namespace bl;

TEST(Analysis, SphereCylinderPlaneAndComb) {
    const auto sphere = BRepPrimAPI_MakeSphere(10).Shape();
    for (auto kind : {kernel::CurvatureKind::Mean, kernel::CurvatureKind::Gaussian,
                      kernel::CurvatureKind::Minimum, kernel::CurvatureKind::Maximum}) {
        const auto field = kernel::curvatureMap(sphere, kind);
        const double expected = kind == kernel::CurvatureKind::Gaussian ? 0.01 : 0.1;
        EXPECT_NEAR(field.minimum, expected, 1e-6);
        EXPECT_NEAR(field.maximum, expected, 1e-6);
    }
    const auto cylinder = BRepPrimAPI_MakeCylinder(4, 10).Shape();
    const auto field = kernel::curvatureMap(cylinder, kernel::CurvatureKind::Mean);
    EXPECT_NEAR(field.minimum, 0, 1e-6);
    EXPECT_NEAR(field.maximum, 0.125, 1e-6);
    for (TopExp_Explorer it(cylinder, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = TopoDS::Face(it.Current());
        const auto c = kernel::curvatureAt(face, 0, 0);
        EXPECT_NEAR(c.minimum, 0, 1e-6);
        EXPECT_NEAR(c.maximum, kernel::planeOfFace(face) ? 0 : 0.25, 1e-6);
    }
    const auto edge = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(), gp_Dir(0, 0, 1)), 4)).Edge();
    const auto teeth = kernel::curvatureComb(edge, 21);
    ASSERT_EQ(teeth.size(), 21u);
    for (const auto& tooth : teeth) {
        EXPECT_NEAR(tooth.curvature.Magnitude(), 0.25, 1e-8);
        EXPECT_NEAR(tooth.point.Translated(16 * tooth.curvature).Distance(gp_Pnt()), 0, 1e-7);
    }
}

TEST(Analysis, DraftedAndStraightSides) {
    auto box = kernel::namedImport(BRepPrimAPI_MakeBox(20, 15, 8).Shape(), "Base");
    std::vector<TopoDS_Face> sides;
    for (const auto& [face, name] : box.faces) {
        const auto n = kernel::planeOfFace(face)->Axis().Direction();
        if (std::abs(n.X()) > 0.9) {
            sides.push_back(face);
        }
    }
    const gp_Dir up(0, 0, 1);
    const auto body = kernel::draft(box, sides, gp_Pln(gp_Pnt(), up), up, 5, "Draft");
    ASSERT_FALSE(body.isNull());
    const auto along = kernel::draftAnalysis(body.shape, up, 3);
    EXPECT_EQ(along[0].size(), 3u);
    EXPECT_EQ(along[1].size(), 1u);
    EXPECT_EQ(along[2].size(), 2u);
    const auto across = kernel::draftAnalysis(body.shape, gp_Dir(1, 0, 0), 3);
    EXPECT_EQ(across[0].size(), 1u);
    EXPECT_EQ(across[1].size(), 1u);
    EXPECT_EQ(across[2].size(), 4u);
    EXPECT_EQ(kernel::draftAnalysis(BRepPrimAPI_MakeSphere(10).Shape(), up, 2)[3].size(), 1u);
}

TEST(Analysis, ClosestPoints) {
    const auto a = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    for (const auto& b : {BRepPrimAPI_MakeBox(gp_Pnt(15, 0, 0), 8, 8, 8).Shape(),
                          BRepPrimAPI_MakeSphere(gp_Pnt(17, 5, 5), 2).Shape()}) {
        const auto pair = kernel::measurePair(a, b);
        ASSERT_TRUE(pair.valid);
        EXPECT_NEAR(pair.distance, 5, 1e-6);
        EXPECT_NEAR(pair.p1.X(), 10, 1e-6);
        EXPECT_NEAR(pair.p2.X(), 15, 1e-6);
    }
}

TEST(Analysis, DeviationToBoundary) {
    const auto a = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    gp_Trsf scale;
    scale.SetScale(gp_Pnt(5, 5, 5), 1.2);
    const auto b = BRepBuilderAPI_Transform(a, scale, true).Shape();
    const auto same = kernel::deviation(a, a);
    EXPECT_EQ(same.maximum, 0);
    EXPECT_EQ(same.mean, 0);
    EXPECT_EQ(same.rms, 0);
    const auto field = kernel::deviation(a, b);
    EXPECT_NEAR(field.maximum, 1, 1e-6);
    EXPECT_NEAR(field.mean, 1, 1e-6);
    EXPECT_NEAR(field.rms, 1, 1e-6);
    EXPECT_NEAR(kernel::deviation(b, a).maximum, std::sqrt(3.0), 1e-6);
}

TEST(Analysis, DeviationSamplesTheInteriorOfFlatFaces) {
    const auto block = BRepPrimAPI_MakeBox(10, 10, 2).Shape();
    const auto hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(5, 5, -1), gp_Dir(0, 0, 1)), 1, 4).Shape();
    const auto drilled = BRepAlgoAPI_Cut(block, hole).Shape();
    const auto field = kernel::deviation(block, drilled);
    EXPECT_NEAR(field.maximum, 1, 1e-6);
    EXPECT_GT(field.mean, 0);
    EXPECT_GT(field.rms, field.mean);
}

TEST(Analysis, BenchmarkModel) {
    const auto [plate, stock] = bench::analysisPlate();
    ASSERT_FALSE(plate.IsNull());
    ASSERT_FALSE(stock.IsNull());
    const auto groups = kernel::draftAnalysis(plate, gp_Dir(0, 0, 1), 3);
    const auto field = kernel::deviation(plate, stock);
    EXPECT_EQ(groups[2].size(), 34u);
    EXPECT_GT(field.maximum, 1);
    EXPECT_LE(field.maximum, 2.501);
}

TEST(Analysis, SavedSectionRoundTripAndUndo) {
    QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("section.blpart"));
    const auto name = QStringLiteral("Cross section");
    doc::Document d(doc::DocumentType::Part, path);
    const doc::SectionSpec spec{doc::SectionSpec::Face, gp_Pln(gp_Pnt(1, 2, 3), gp_Dir(1, 1, 0)), 4, true, false};
    ASSERT_TRUE(d.transact(name, [&](auto& model) {
        model.sections.insert(name, spec);
        return true;
    }));
    ASSERT_TRUE(doc::savePart(d.model(), path));
    auto file = doc::loadPart(path);
    ASSERT_TRUE(file.ok);
    EXPECT_EQ(file.model.sections.value(name), spec);
    d.undo();
    EXPECT_TRUE(d.model().sections.isEmpty());
    d.redo();
    EXPECT_EQ(d.model().sections.value(name), spec);
}
