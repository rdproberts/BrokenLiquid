// Emboss and engrave (PLAN.md 12.1).

#include "kernel/Emboss.h"
#include "kernel/Fonts.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Spline.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl;
using namespace bl::kernel;

namespace {

constexpr double kPi = std::numbers::pi;

// A 10 x 4 rectangle with a 1 mm round hole in it, centred on the sketch origin.
Profile plate(const gp_Ax3& plane) {
    sketch::Sketch s;
    sketch::addRectangle(s, {-5, -2}, {5, 2});
    s.addCircle(3, 0, 0.5);
    const sketch::Contours contours = sketch::findRegions(s);
    std::string error;
    Profile p = buildProfile(s, plane, contours, defaultRegions(contours), &error);
    EXPECT_FALSE(p.empty()) << error;
    return p;
}

constexpr double kPlateArea = 40 - kPi * 0.25;

TopoDS_Face faceWhere(const TopoDS_Shape& solid, GeomAbs_SurfaceType type, double z = -1) {
    for (TopExp_Explorer it(solid, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face f = TopoDS::Face(it.Current());
        const auto stats = computeStats(f);
        BRepAdaptor_Surface s(f);
        if (s.GetType() == type && (z < 0 || std::abs(stats.bbox[2] - z) < 1e-6)) {
            return f;
        }
    }
    return {};
}

} // namespace

TEST(Emboss, OnAFlatFace) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(-10, -10, 0), 20, 20, 5).Shape();
    const TopoDS_Face top = faceWhere(box, GeomAbs_Plane, 5);
    ASSERT_FALSE(top.IsNull());
    const gp_Ax3 sketch(gp_Pnt(0, 0, 12), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0)); // above it, parallel
    for (const double h : {1.5, -1.0}) {
        std::string error;
        const NamedShape tool = embossTool(plate(sketch), sketch, top, h, "E", error);
        ASSERT_FALSE(tool.isNull()) << error;
        const TopoDS_Shape result = h > 0 ? BRepAlgoAPI_Fuse(box, tool.shape).Shape() : BRepAlgoAPI_Cut(box, tool.shape).Shape();
        const auto stats = computeStats(result);
        EXPECT_TRUE(stats.valid);
        EXPECT_EQ(stats.solids, 1);
        EXPECT_NEAR(stats.volume, 2000 + h * kPlateArea, 1e-3) << h;
        EXPECT_NEAR(stats.bbox[5], h > 0 ? 5 + h : 5, 1e-6);
    }
}

TEST(Emboss, WrappedRoundACylinder) {
    const double r = 10;
    const TopoDS_Shape rod = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -10), gp_Dir(0, 0, 1)), r, 20).Shape();
    const TopoDS_Face side = faceWhere(rod, GeomAbs_Cylinder);
    ASSERT_FALSE(side.IsNull());
    // On the Front-like plane y = -20, facing -y: the shape lands on the side of the rod facing it.
    const gp_Ax3 sketch(gp_Pnt(0, -20, 0), gp_Dir(0, -1, 0), gp_Dir(1, 0, 0));
    for (const double h : {1.0, -0.5}) {
        std::string error;
        const NamedShape tool = embossTool(plate(sketch), sketch, side, h, "E", error);
        ASSERT_FALSE(tool.isNull()) << error;
        const TopoDS_Shape result = h > 0 ? BRepAlgoAPI_Fuse(rod, tool.shape).Shape() : BRepAlgoAPI_Cut(rod, tool.shape).Shape();
        const auto stats = computeStats(result);
        EXPECT_TRUE(stats.valid);
        EXPECT_EQ(stats.solids, 1);
        // The shape's area is kept on the surface of the rod: its solid is the area times the mean
        // radius over the radius, times the height.
        const double change = kPlateArea * (r + h / 2) / r * h;
        EXPECT_NEAR(stats.volume, kPi * r * r * 20 + change, 0.01 * std::abs(change)) << h;
        // It faces the sketch: on the -y side, 10 mm round (10/r radians), within the rod's height.
        if (h > 0) {
            EXPECT_NEAR(stats.bbox[1], -(r + h), 1e-3);
        }
    }
    // In a 10 mm radius hole through a block: raised into the hole, or cut into its wall.
    const TopoDS_Shape block = BRepAlgoAPI_Cut(BRepPrimAPI_MakeBox(gp_Pnt(-15, -15, -10), 30, 30, 20).Shape(), rod).Shape();
    const TopoDS_Face wall = faceWhere(block, GeomAbs_Cylinder);
    ASSERT_FALSE(wall.IsNull());
    for (const double h : {1.0, -0.5}) {
        std::string error;
        const NamedShape tool = embossTool(plate(sketch), sketch, wall, h, "E", error);
        ASSERT_FALSE(tool.isNull()) << error;
        const TopoDS_Shape result = h > 0 ? BRepAlgoAPI_Fuse(block, tool.shape).Shape() : BRepAlgoAPI_Cut(block, tool.shape).Shape();
        const auto stats = computeStats(result);
        EXPECT_TRUE(stats.valid);
        EXPECT_EQ(stats.solids, 1);
        const double change = kPlateArea * (r - h / 2) / r * h;
        EXPECT_NEAR(stats.volume, 30 * 30 * 20 - kPi * r * r * 20 + change, 0.01 * std::abs(change)) << h;
    }
    // A sketch wider than the rod is round, a sketch across the axis.
    sketch::Sketch wide;
    sketch::addRectangle(wide, {-40, -1}, {40, 1});
    const auto contours = sketch::findRegions(wide);
    std::string error;
    const Profile wideProfile = buildProfile(wide, sketch, contours, defaultRegions(contours), &error);
    EXPECT_TRUE(embossTool(wideProfile, sketch, side, 1, "E", error).isNull());
    EXPECT_NE(error.find("wider"), std::string::npos) << error;
    const gp_Ax3 across(gp_Pnt(0, 0, 20), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    EXPECT_TRUE(embossTool(plate(across), across, side, 1, "E", error).isNull());
}

TEST(Emboss, AtTheBackOfAShaftAndPastItsEnd) {
    const TopoDS_Shape shaft = BRepPrimAPI_MakeCylinder(10.0, 40.0).Shape();
    const TopoDS_Face face = faceWhere(shaft, GeomAbs_Cylinder);
    // A plane touching the shaft, its x going round and its y along the axis; the plate moved along x
    // comes to the back, where the shaft's face begins and ends.
    const auto at = [&](double across, double along) {
        const gp_Ax3 plane(gp_Pnt(10, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 1, 0));
        sketch::Sketch s;
        sketch::addRectangle(s, {across - 5, along - 2}, {across + 5, along + 2});
        s.addCircle(across + 3, along, 0.5);
        const sketch::Contours contours = sketch::findRegions(s);
        std::string error;
        const Profile p = buildProfile(s, plane, contours, defaultRegions(contours), &error);
        const NamedShape tool = embossTool(p, plane, face, 1.0, "E", error);
        if (tool.isNull()) {
            EXPECT_FALSE(error.empty());
            return 0.0;
        }
        return shapeVolume(BRepAlgoAPI_Fuse(shaft, tool.shape).Shape()) - shapeVolume(shaft);
    };
    const double raised = kPlateArea * (11.0 * 11.0 - 10.0 * 10.0) / 20.0;
    for (const double across : {0.0, 25.0, 10.0 * kPi - 1.0, 10.0 * kPi, 10.0 * kPi + 4.0, -10.0 * kPi, 45.0}) {
        EXPECT_NEAR(at(across, 20.0), raised, 1e-3) << across;
    }
    EXPECT_NEAR(at(0.0, 38.0), raised, 1e-3); // up to the end
    EXPECT_EQ(at(0.0, 39.0), 0.0);            // over it
    EXPECT_EQ(at(0.0, 60.0), 0.0);            // beside the shaft altogether
}

TEST(Emboss, CurvedShapesMeasureTrue) {
    // A closed spline and a circle wrapped round a rod: their walls are long splines, which the
    // volume must be measured over span by span.
    const TopoDS_Shape rod = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 10, 30).Shape();
    const gp_Ax3 sketch(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0), gp_Dir(1, 0, 0));
    sketch::Sketch s;
    s.addSpline({{-4, -22}, {0, -20}, {4, -22}, {5, -18}, {0, -15}, {-5, -17}}, true, 3, true);
    s.addCircle(-6, -10, 2);
    const auto contours = sketch::findRegions(s);
    std::string error;
    const Profile profile = buildProfile(s, sketch, contours, defaultRegions(contours), &error);
    ASSERT_EQ(profile.faces.size(), 2u) << error;
    double area = 0;
    for (const auto& f : profile.faces) {
        area += computeStats(f).area;
    }
    const NamedShape tool = embossTool(profile, sketch, faceWhere(rod, GeomAbs_Cylinder), 1, "E", error);
    ASSERT_FALSE(tool.isNull()) << error;
    // From 0.05 inside the rod to 1 proud: 1.05 thick, its middle 0.475 out from the surface.
    EXPECT_NEAR(computeStats(tool.shape).volume, area * 1.05 * 1.0475, 1e-3 * area);
    EXPECT_NEAR(computeStats(BRepAlgoAPI_Fuse(rod, tool.shape).Shape()).volume,
                kPi * 100 * 30 + area * 1.0 * 1.05, 1e-3 * area);
}

TEST(Emboss, TextMeasuresTrue) {
    // Letters are splines with corners: their faces, and the face they stand on, are measured with
    // care (the fixed rule is off by percents on them).
    const TopoDS_Shape rod = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), 10, 30).Shape();
    const gp_Ax3 sketch(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0), gp_Dir(1, 0, 0));
    sketch::Sketch s;
    sketch::Text t;
    t.text = "BL";
    t.height = 6;
    t.align = sketch::TextAlign::Middle;
    ASSERT_TRUE(layoutText(t));
    s.addText(t, {0, -22});
    const auto contours = sketch::findRegions(s);
    std::string error;
    const Profile profile = buildProfile(s, sketch, contours, defaultRegions(contours), &error);
    ASSERT_EQ(profile.faces.size(), 2u) << error;
    double area = 0;
    for (const auto& f : profile.faces) {
        area += computeStats(f).area;
    }
    // The default font varies. Measure its sketch outlines independently of the solid.
    // Holes run the other way, so their signed areas subtract from the letters.
    double signedArea = 0, perimeter = 0;
    std::vector<sketch::P2> points;
    for (const auto& curve : s.curves()) {
        sketch::splineOf(s, curve)->sample(512, points);
        for (size_t i = 1; i < points.size(); ++i) {
            signedArea += 0.5 * sketch::cross(points[i - 1], points[i]);
            perimeter += sketch::length(points[i] - points[i - 1]);
        }
    }
    EXPECT_NEAR(area, std::abs(signedArea), 1e-3);
    const NamedShape tool = embossTool(profile, sketch, faceWhere(rod, GeomAbs_Cylinder), 1, "E", error);
    ASSERT_FALSE(tool.isNull()) << error;
    // From 9.95 to 11 mm out, lengths kept at 10: (11^2 - 9.95^2) / 20 of the area.
    EXPECT_NEAR(computeStats(tool.shape).volume, area * (121 - 9.95 * 9.95) / 20, 1e-4 * area);
    EXPECT_NEAR(computeStats(BRepAlgoAPI_Fuse(rod, tool.shape).Shape()).volume, kPi * 3000 + area * 1.05, 1e-4 * area);
    // Extruded, its walls are splines swept along a line: the fixed rule was 5% out on the volume.
    const auto extruded = computeStats(extrude(profile, sketch.Direction(), 1, "X", "S", &error).shape);
    EXPECT_NEAR(extruded.volume, area, 1e-4 * area);
    EXPECT_NEAR(extruded.area, 2 * std::abs(signedArea) + perimeter, 0.01);
}
