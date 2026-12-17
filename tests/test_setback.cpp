// Setback corners: where three rounded edges meet, one smooth patch instead of the rolling-ball corner
// (PLAN.md 12.1). The kernel operation, and the fillet feature that uses it.

#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Tool.hxx>
#include <Geom2d_Curve.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace bl;

namespace {

kernel::NamedShape box() {
    return kernel::namedImport(BRepPrimAPI_MakeBox(60.0, 40.0, 20.0).Shape(), "Box");
}

std::vector<TopoDS_Edge> allEdges(const kernel::NamedShape& body) {
    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer ex(body.shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        if (std::none_of(edges.begin(), edges.end(), [&](const TopoDS_Edge& e) { return e.IsSame(ex.Current()); })) {
            edges.push_back(TopoDS::Edge(ex.Current()));
        }
    }
    return edges;
}

int countFaces(const TopoDS_Shape& shape) {
    int n = 0;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        ++n;
    }
    return n;
}

std::vector<TopoDS_Face> named(const kernel::NamedShape& body, const std::string& prefix) {
    std::vector<TopoDS_Face> faces;
    for (const auto& [face, name] : body.faces) {
        if (name.rfind(prefix, 0) == 0) {
            faces.push_back(face);
        }
    }
    return faces;
}

gp_Dir normalAt(const TopoDS_Face& face, const TopoDS_Edge& edge, double t) {
    double first = 0, last = 0;
    const Handle(Geom2d_Curve) pcurve = BRep_Tool::CurveOnSurface(edge, face, first, last);
    const gp_Pnt2d uv = pcurve->Value(first + t * (last - first));
    BRepLProp_SLProps props(BRepAdaptor_Surface(face), uv.X(), uv.Y(), 1, 1e-7);
    gp_Dir n = props.Normal();
    return face.Orientation() == TopAbs_REVERSED ? n.Reversed() : n;
}

// The largest angle, in degrees, between a face and its neighbours along its edges.
double worstKink(const TopoDS_Shape& body, const TopoDS_Face& face) {
    double worst = 0;
    for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(ex.Current());
        for (const TopoDS_Face& other : kernel::adjacentFaces(body, edge)) {
            if (other.IsSame(face)) {
                continue;
            }
            for (double t : {0.25, 0.5, 0.75}) {
                worst = std::max(worst, normalAt(face, edge, t).Angle(normalAt(other, edge, t)) * 180 / std::numbers::pi);
            }
        }
    }
    return worst;
}

} // namespace

// Every corner of a box rounded all round: eight patches, each running on smoothly into the three
// rounds and three faces round it; the body is as large as with ball corners give or take a little.
TEST(Setback, BoxCornersArePatchedSmoothly) {
    const kernel::NamedShape body = box();
    std::string error;
    const kernel::NamedShape plain = kernel::fillet(body, allEdges(body), 3.0, "R", &error);
    ASSERT_FALSE(plain.isNull()) << error;
    const kernel::NamedShape set = kernel::fillet(body, allEdges(body), 3.0, "R", &error, 0.0, 8.0);
    ASSERT_FALSE(set.isNull()) << error;
    EXPECT_TRUE(kernel::isValid(set.shape));
    EXPECT_EQ(countFaces(set.shape), countFaces(plain.shape));
    EXPECT_TRUE(named(set, "R/Corner(").empty());
    const std::vector<TopoDS_Face> patches = named(set, "R/Setback(");
    ASSERT_EQ(patches.size(), 8u);
    EXPECT_EQ(named(set, "R/Blend(").size(), 12u);
    for (const TopoDS_Face& patch : patches) {
        EXPECT_LT(worstKink(set.shape, patch), 1.0);
    }
    const double v0 = kernel::computeStats(plain.shape).volume, v1 = kernel::computeStats(set.shape).volume;
    EXPECT_NEAR(v1, v0, 0.01 * v0);
    // The same corner keeps its name when the radius changes.
    const kernel::NamedShape again = kernel::fillet(body, allEdges(body), 2.5, "R", &error, 0.0, 8.0);
    ASSERT_FALSE(again.isNull()) << error;
    std::vector<std::string> a, b;
    for (const auto& [face, name] : set.faces) {
        if (name.rfind("R/Setback(", 0) == 0) a.push_back(name);
    }
    for (const auto& [face, name] : again.faces) {
        if (name.rfind("R/Setback(", 0) == 0) b.push_back(name);
    }
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    EXPECT_EQ(a, b);
}

// A setback inside the rounded corner, or one that reaches the next corner, is refused with a reason.
TEST(Setback, RefusesSizesThatDoNotFit) {
    const kernel::NamedShape body = box();
    std::string error;
    EXPECT_TRUE(kernel::fillet(body, allEdges(body), 3.0, "R", &error, 0.0, 3.0).isNull());
    EXPECT_NE(error.find("larger"), std::string::npos) << error;
    error.clear();
    EXPECT_TRUE(kernel::fillet(body, allEdges(body), 3.0, "R", &error, 0.0, 11.0).isNull());
    EXPECT_NE(error.find("overlap"), std::string::npos) << error;
}

// Where only two picked edges meet there is no corner to set back: the result is the plain fillet.
TEST(Setback, TwoEdgesLeaveTheFilletAlone) {
    const kernel::NamedShape body = box();
    std::vector<TopoDS_Edge> two;
    for (const TopoDS_Edge& e : allEdges(body)) {
        const gp_Pnt a = BRep_Tool::Pnt(TopExp::FirstVertex(e)), b = BRep_Tool::Pnt(TopExp::LastVertex(e));
        if (a.Z() > 19 && b.Z() > 19 && (a.X() < 1 || a.Y() < 1) && (b.X() < 1 || b.Y() < 1)) {
            two.push_back(e); // the two top edges through the origin corner's column
        }
    }
    ASSERT_EQ(two.size(), 2u);
    std::string error;
    const kernel::NamedShape set = kernel::fillet(body, two, 3.0, "R", &error, 0.0, 8.0);
    ASSERT_FALSE(set.isNull()) << error;
    EXPECT_TRUE(named(set, "R/Setback(").empty());
}
