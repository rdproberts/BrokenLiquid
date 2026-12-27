#include "kernel/Faults.h"
#include "kernel/Features.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shell.hxx>
#include <gp_Ax2.hxx>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

// 40 x 20 x 10 block with a 6 mm through hole.
TopoDS_Shape blockWithHole() {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape();
    const TopoDS_Shape pin = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 10, -1), gp::DZ()), 3.0, 12.0).Shape();
    BRepAlgoAPI_Cut cut(box, pin);
    cut.Build();
    return cut.Shape();
}

} // namespace

// Reads through a reference that is not there, as the modelling library does on some shapes.
int* volatile s_nowhere = nullptr;
#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
void fault() { *s_nowhere = 1; }

TEST(Faults, AFaultIsAFailureAndLeavesNothingBehind) {
    std::string what;
    for (int i = 0; i < 2; ++i) { // the second as well as the first
        what.clear();
        EXPECT_FALSE(bl::kernel::catchingFaults(
            [] {
                const bl::kernel::TimeLimit none(0.0);
                fault();
            },
            &what));
        EXPECT_FALSE(what.empty());
    }
    // One inside another: only the inner work is lost.
    bool wentOn = false;
    EXPECT_TRUE(bl::kernel::catchingFaults(
        [&] {
            std::string inner;
            wentOn = !bl::kernel::catchingFaults(fault, &inner);
        },
        &what));
    EXPECT_TRUE(wentOn);
    // The limit of the work that faulted, long over, does not stop what comes after it.
    std::string error;
    const bl::kernel::NamedShape a{BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape()}, b{BRepPrimAPI_MakeBox(5.0, 5.0, 20.0).Shape()};
    EXPECT_FALSE(bl::kernel::cut(a, b, &error).isNull()) << error;
}

TEST(ShapeInfo, BoxStats) {
    const auto s = bl::kernel::computeStats(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape());
    EXPECT_EQ(s.solids, 1);
    EXPECT_EQ(s.faces, 6);
    EXPECT_EQ(s.edges, 12);
    EXPECT_EQ(s.vertices, 8);
    EXPECT_NEAR(s.volume, 6000.0, 1e-6);
    EXPECT_NEAR(s.area, 2 * (200.0 + 600.0 + 300.0), 1e-6);
    EXPECT_TRUE(s.valid);
}

TEST(ShapeInfo, BooleanResult) {
    const auto s = bl::kernel::computeStats(blockWithHole());
    EXPECT_EQ(s.solids, 1);
    EXPECT_EQ(s.faces, 7); // 6 planar + 1 cylindrical
    EXPECT_NEAR(s.volume, 40.0 * 20.0 * 10.0 - M_PI * 9.0 * 10.0, 1e-3);
    EXPECT_TRUE(s.valid);
}

TEST(ShapeInfo, CheckGeometry) {
    // A clean box.
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape();
    const bl::kernel::GeometryCheck good = bl::kernel::checkGeometry(box);
    EXPECT_TRUE(good.valid);
    EXPECT_TRUE(good.ok());
    EXPECT_TRUE(good.faults.empty());
    EXPECT_EQ(good.solids, 1);
    EXPECT_EQ(good.openEdges, 0);
    EXPECT_GT(good.maxTolerance, 0.0);
    EXPECT_LT(good.maxTolerance, 1e-3);
    // Edges shorter than the limit are counted (all twelve, with a limit past the longest).
    EXPECT_EQ(bl::kernel::checkGeometry(box, 100.0).smallEdges, 12);

    // A solid whose shell lacks a face: four edges have a face on one side only.
    BRep_Builder builder;
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    int n = 0;
    for (TopExp_Explorer it(box, TopAbs_FACE); it.More(); it.Next()) {
        if (n++ < 5) {
            builder.Add(shell, it.Current());
        }
    }
    TopoDS_Solid open;
    builder.MakeSolid(open);
    builder.Add(open, shell);
    const bl::kernel::GeometryCheck gap = bl::kernel::checkGeometry(open);
    EXPECT_EQ(gap.openEdges, 4);
    EXPECT_FALSE(gap.ok());
    if (!gap.valid) {
        EXPECT_FALSE(gap.faults.empty());
    }
}

TEST(StepIO, ExportImportRoundTrip) {
    const fs::path dir = fs::temp_directory_path() / "bl_tests";
    fs::create_directories(dir);
    const fs::path file = dir / "roundtrip_block.step";
    fs::remove(file);

    const TopoDS_Shape part = blockWithHole();
    std::string error;
    ASSERT_TRUE(bl::kernel::exportStep(part, file, &error)) << error;
    ASSERT_TRUE(fs::exists(file));

    const auto result = bl::kernel::importStep(file);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_EQ(result.roots.size(), 1u);
    const auto before = bl::kernel::computeStats(part);
    const auto after = bl::kernel::computeStats(result.roots.front().shape);
    EXPECT_EQ(after.solids, 1);
    EXPECT_EQ(after.faces, before.faces);
    EXPECT_NEAR(after.volume, before.volume, before.volume * 1e-6);
    EXPECT_TRUE(after.valid);
}

TEST(StepIO, MissingFileFails) {
    const auto result = bl::kernel::importStep("Z:/definitely/not/here.step");
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
}
