#include "kernel/RibDome.h"

#include "kernel/Features.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepLib.hxx>
#include <BRep_Tool.hxx>
#include <GeomConvert.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Cylinder.hxx>

#include <cmath>
#include <numbers>

namespace bl::kernel {
namespace {

// Every section parallel to the base is a scaled copy of the rim. In the height
// direction the three weighted poles give an exact quarter ellipse. For a smooth
// join, three poles in line give zero curvature at the upright side instead.
TopoDS_Face patch(const TopoDS_Edge& edge, const gp_Pnt& centre, const gp_Vec& rise, bool smooth) {
    double first, last;
    const auto curve = BRep_Tool::Curve(edge, first, last);
    auto rim = GeomConvert::CurveToBSplineCurve(new Geom_TrimmedCurve(curve, first, last));
    if (rim->IsPeriodic()) {
        rim->SetNotPeriodic();
    }
    const int n = smooth ? 4 : 3;
    NCollection_Array2<gp_Pnt> poles(1, rim->NbPoles(), 1, n);
    NCollection_Array2<double> weights(1, rim->NbPoles(), 1, n);
    for (int i = 1; i <= rim->NbPoles(); ++i) {
        const auto p = rim->Pole(i);
        poles(i, 1) = p;
        if (smooth) {
            poles(i, 2) = p.Translated(rise * 0.5);
        }
        poles(i, n - 1) = p.Translated(rise);
        poles(i, n) = centre.Translated(rise);
        for (int j = 1; j <= n; ++j) {
            weights(i, j) = rim->Weight(i) * (!smooth && j == 2 ? std::numbers::sqrt2 / 2 : 1);
        }
    }
    NCollection_Array1<double> knots(1, 2);
    knots(1) = 0;
    knots(2) = 1;
    NCollection_Array1<int> mult(1, 2);
    mult.Init(n);
    Handle(Geom_BSplineSurface) surface = new Geom_BSplineSurface(
        poles, weights, rim->Knots(), knots, rim->Multiplicities(), mult, rim->Degree(), n - 1);
    return BRepBuilderAPI_MakeFace(surface, 1e-7).Face();
}

bool upright(const TopoDS_Face& side, const gp_Dir& normal) {
    const BRepAdaptor_Surface surface(side);
    if (surface.GetType() == GeomAbs_Plane) {
        return std::abs(surface.Plane().Axis().Direction().Dot(normal)) < 1e-8;
    }
    return surface.GetType() == GeomAbs_Cylinder &&
           surface.Cylinder().Axis().Direction().IsParallel(normal, 1e-8);
}

} // namespace

NamedShape dome(const NamedShape& body, const TopoDS_Face& face, double height, bool continuous,
                const std::string& key, std::string& error) {
    const auto fail = [&](const char* why) {
        error = why;
        return NamedShape{};
    };
    const auto plane = planeOfFace(face);
    if (!plane) {
        return fail("Pick a flat face.");
    }
    if (!(std::abs(height) > 1e-6 && std::abs(height) <= kModelLimit)) {
        return fail("Give the dome a non-zero height up to 1 km.");
    }
    TopExp_Explorer wires(face, TopAbs_WIRE);
    if (!wires.More()) {
        return fail("Choose a face with an outer rim.");
    }
    wires.Next();
    const auto centre = signatureOf(face).centroid;
    if (wires.More() || BRepClass_FaceClassifier(face, centre, 1e-7).State() != TopAbs_IN) {
        return fail("Choose a face without holes and with its centre inside the rim.");
    }
    const auto axis = plane->Axis().Direction();
    const gp_Vec rise = gp_Vec(axis) * height;
    if (height < 0 &&
        BRepClass3d_SolidClassifier(body.shape, centre.Translated(rise), 1e-7).State() != TopAbs_IN) {
        return fail("The dent reaches through the body. Reduce its depth.");
    }

    BRepBuilderAPI_Sewing sew;
    std::vector<std::pair<TopoDS_Face, std::string>> faces;
    faces.emplace_back(TopoDS::Face(BRepBuilderAPI_Copy(face).Shape()), key + "/Base");
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        const auto& edge = TopoDS::Edge(it.Current());
        if (continuous) {
            const auto neighbours = adjacentFaces(body.shape, edge);
            if (neighbours.size() != 2 ||
                !upright(neighbours.front().IsSame(face) ? neighbours.back() : neighbours.front(), axis)) {
                return fail("A continuous dome needs upright flat or cylindrical sides. Choose elliptical.");
            }
        }
        faces.emplace_back(patch(edge, centre, rise, continuous), key + "/Side(" + edgeName(body, edge) + ")");
    }
    for (const auto& item : faces) {
        sew.Add(item.first);
    }
    sew.Perform();
    const auto shell = sew.SewedShape();
    if (shell.IsNull() || shell.ShapeType() != TopAbs_SHELL) {
        return fail("The cap could not be closed. Choose a simpler face.");
    }
    auto solid = BRepBuilderAPI_MakeSolid(TopoDS::Shell(shell)).Solid();
    if (!BRepLib::OrientClosedSolid(solid) || !BRepCheck_Analyzer(solid).IsValid()) {
        return fail("The rim cannot take this dome. Try a smaller height or a simpler face.");
    }
    NamedShape result;
    result.shape = solid;
    for (const auto& [part, name] : faces) {
        result.add(sew.IsModified(part) ? TopoDS::Face(sew.Modified(part)) : part, name);
    }
    orientAsInShape(result);
    return result;
}

} // namespace bl::kernel
