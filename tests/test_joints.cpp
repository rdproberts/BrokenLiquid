// Plate joints and dogbone reliefs (PLAN.md 12.1).

#include "kernel/Features.h"
#include "kernel/Joints.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <cmath>
#include <gtest/gtest.h>
#include <numbers>

using namespace bl::kernel;

namespace {

TopoDS_Shape box(double x0, double y0, double z0, double x1, double y1, double z1) {
    return BRepPrimAPI_MakeBox(gp_Pnt(x0, y0, z0), gp_Pnt(x1, y1, z1)).Shape();
}

double volumeOf(const TopoDS_Shape& shape) {
    return massProperties(shape, 0).volume;
}

int solids(const TopoDS_Shape& shape) {
    int n = 0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        ++n;
    }
    return n;
}

// The two plates with the joint cut, checked to be sound and not to run into each other.
std::pair<TopoDS_Shape, TopoDS_Shape> joined(const TopoDS_Shape& a, const TopoDS_Shape& b,
                                             const JointSizes& sizes) {
    const NamedShape first = namedImport(a, "A"), second = namedImport(b, "B");
    std::string error;
    const JointCuts cuts = jointCuts(first, second, sizes, "J", error);
    EXPECT_FALSE(cuts.fromFirst.isNull()) << error;
    EXPECT_FALSE(cuts.fromSecond.isNull()) << error;
    if (cuts.fromFirst.isNull() || cuts.fromSecond.isNull()) {
        return {};
    }
    const NamedShape a2 = cut(first, cuts.fromFirst, &error), b2 = cut(second, cuts.fromSecond, &error);
    EXPECT_FALSE(a2.isNull()) << error;
    EXPECT_FALSE(b2.isNull()) << error;
    EXPECT_TRUE(BRepCheck_Analyzer(a2.shape).IsValid());
    EXPECT_TRUE(BRepCheck_Analyzer(b2.shape).IsValid());
    EXPECT_EQ(solids(a2.shape), 1);
    EXPECT_EQ(solids(b2.shape), 1);
    EXPECT_NEAR(volumeOf(BRepAlgoAPI_Common(a2.shape, b2.shape).Shape()), 0.0, 1e-6);
    return {a2.shape, b2.shape};
}

bool inside(const TopoDS_Shape& solid, const gp_Pnt& p) {
    BRepClass3d_SolidClassifier c(solid, p, 1e-7);
    return c.State() == TopAbs_IN;
}

} // namespace

TEST(Joints, CornerFingers) {
    // A floor plate and a wall standing on its back edge, overlapping in a 100 x 6 x 6 bar.
    const TopoDS_Shape floor = box(0, 0, 0, 100, 60, 6), wall = box(0, 0, 0, 100, 6, 40);
    const double bar = 100.0 * 6 * 6;
    const auto [a, b] = joined(floor, wall, {});
    // Fingers 1, 3 and 5 stay on the floor, 2 and 4 on the wall: together they fill the bar.
    EXPECT_NEAR(volumeOf(a), volumeOf(floor) - 0.4 * bar, 1e-6 * bar);
    EXPECT_NEAR(volumeOf(b), volumeOf(wall) - 0.6 * bar, 1e-6 * bar);
    EXPECT_TRUE(inside(a, gp_Pnt(10, 3, 3))); // finger 1: the floor's
    EXPECT_TRUE(inside(b, gp_Pnt(30, 3, 3))); // finger 2: the wall's
    EXPECT_FALSE(inside(a, gp_Pnt(30, 3, 3)));

    // Flipped, the ends go to the wall; with a clearance every finger is half of it narrower than
    // its slot, so each of the four places where fingers meet leaves a 0.25 mm gap.
    JointSizes sizes;
    sizes.flip = true;
    sizes.clearance = 0.5;
    const auto [c, d] = joined(floor, wall, sizes);
    EXPECT_TRUE(inside(d, gp_Pnt(10, 3, 3)));
    EXPECT_TRUE(inside(c, gp_Pnt(30, 3, 3)));
    EXPECT_NEAR(volumeOf(c) + volumeOf(d), volumeOf(floor) + volumeOf(wall) - bar - 4 * 0.25 * 36,
                1e-6 * bar);
    EXPECT_FALSE(inside(c, gp_Pnt(40.1, 3, 3)));
    EXPECT_FALSE(inside(d, gp_Pnt(40.1, 3, 3)));
}

TEST(Joints, TabsAndSlots) {
    // A shelf standing in the middle of a base, through its thickness: tabs on the shelf, slots
    // through the base.
    const TopoDS_Shape base = box(0, 0, 0, 120, 60, 6), shelf = box(10, 27, 0, 110, 33, 50);
    JointSizes sizes;
    sizes.fingers = 5;
    const auto [a, b] = joined(base, shelf, sizes);
    EXPECT_NEAR(volumeOf(a), volumeOf(base) - 2 * 20 * 6 * 6, 1e-3);
    EXPECT_NEAR(volumeOf(b), volumeOf(shelf) - 3 * 20 * 6 * 6, 1e-3);
    EXPECT_FALSE(inside(a, gp_Pnt(40, 30, 3))); // a slot through the base
    EXPECT_TRUE(inside(b, gp_Pnt(40, 30, 3)));  // the tab in it
    EXPECT_TRUE(inside(a, gp_Pnt(20, 30, 3)));
}

TEST(Joints, PlatesThatDoNotOverlap) {
    const NamedShape a = namedImport(box(0, 0, 0, 10, 10, 2), "A"),
                     b = namedImport(box(20, 0, 0, 30, 10, 2), "B");
    std::string error;
    EXPECT_TRUE(jointCuts(a, b, {}, "J", error).fromFirst.isNull());
    EXPECT_NE(error.find("overlap"), std::string::npos) << error;
    JointSizes few;
    few.fingers = 1;
    EXPECT_TRUE(jointCuts(a, b, few, "J", error).fromFirst.isNull());
    const NamedShape c = namedImport(box(5, 0, 0, 15, 10, 2), "C");
    JointSizes wide;
    wide.clearance = 3;
    EXPECT_TRUE(jointCuts(a, c, wide, "J", error).fromFirst.isNull());
    EXPECT_NE(error.find("clearance"), std::string::npos) << error;
}

TEST(Joints, DogbonesInsideCorners) {
    // A plate with a pocket cut right through and one 4 mm deep: four inside corners each, upright.
    TopoDS_Shape plate = box(0, 0, 0, 80, 40, 10);
    plate = BRepAlgoAPI_Cut(plate, box(10, 10, -1, 30, 30, 11)).Shape();
    plate = BRepAlgoAPI_Cut(plate, box(45, 10, 6, 70, 30, 11)).Shape();
    const NamedShape body = namedImport(plate, "P");
    int corners = 0, tight = 0;
    std::string error;
    const NamedShape tool = dogboneTool(body, gp::DZ(), false, 6.0, "D", corners, tight, error);
    ASSERT_FALSE(tool.isNull()) << error;
    EXPECT_EQ(corners, 8);
    const NamedShape relieved = cut(body, tool, &error);
    ASSERT_FALSE(relieved.isNull()) << error;
    EXPECT_TRUE(BRepCheck_Analyzer(relieved.shape).IsValid());
    EXPECT_FALSE(
        relieved
            .find("D/Relief(" +
                  edgeName(body,
                           [&] {
                               for (TopExp_Explorer it(plate, TopAbs_EDGE); it.More(); it.Next()) {
                                   const TopoDS_Edge& e = TopoDS::Edge(it.Current());
                                   if (sharpEdge(plate, e) && !edgeName(body, e).empty()) {
                                       BRepAdaptor_Curve c(e);
                                       const gp_Pnt m = c.Value((c.FirstParameter() + c.LastParameter()) / 2);
                                       if (std::abs(m.X() - 10) < 1e-6 && std::abs(m.Y() - 10) < 1e-6) {
                                           return e;
                                       }
                                   }
                               }
                               return TopoDS_Edge();
                           }()) +
                  ")")
            .empty());
    // Each hole: a 3 mm circle through the corner, its centre 3 mm into the pocket on the bisector,
    // so it bites 3 - 3 / sqrt 2 into each wall.
    const double a = 3.0 / std::numbers::sqrt2, bite = 3.0 - a;
    EXPECT_FALSE(inside(relieved.shape, gp_Pnt(10 + a, 10 - bite + 0.05, 5)));
    EXPECT_TRUE(inside(relieved.shape, gp_Pnt(10 + a, 10 - bite - 0.05, 5)));
    EXPECT_TRUE(inside(relieved.shape, gp_Pnt(9.95, 9.95, 5))); // the corner of the material stays
    EXPECT_FALSE(inside(relieved.shape, gp_Pnt(70 - a, 30 + bite - 0.05, 8)));
    EXPECT_TRUE(
        inside(relieved.shape, gp_Pnt(70 - a, 30 + bite - 0.05, 5))); // under the blind pocket's floor
    EXPECT_TRUE(inside(relieved.shape, gp_Pnt(0.05, 0.05, 5)));       // outside corners stay square
    // Two circle segments outside the pocket at each corner: 9 (pi / 2 - 1) mm2.
    EXPECT_NEAR(volumeOf(body.shape) - volumeOf(relieved.shape),
                4 * 9 * (std::numbers::pi / 2 - 1) * (10 + 4), 1e-3);

    // Nothing to relieve along X.
    EXPECT_TRUE(
        dogboneTool(namedImport(box(0, 0, 0, 10, 10, 10), "B"), gp::DZ(), false, 6.0, "D", corners, tight, error).isNull());
    EXPECT_EQ(corners, 0);
    EXPECT_TRUE(dogboneTool(body, gp::DZ(), false, 0.0, "D", corners, tight, error).isNull());
}
