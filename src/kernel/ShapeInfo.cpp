#include "kernel/ShapeInfo.h"

#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <GProp_PrincipalProps.hxx>
#include <gp.hxx>
#include <gp_Mat.hxx>
#include <gp_Vec.hxx>
#include <TopExp.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopTools_ShapeMapHasher.hxx>

#include <algorithm>
#include <array>
#include <cmath>

namespace bl::kernel {

namespace {
int countOf(const TopoDS_Shape& shape, TopAbs_ShapeEnum type) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> map;
    TopExp::MapShapes(shape, type, map);
    return map.Extent();
}
} // namespace

ShapeStats computeStats(const TopoDS_Shape& shape) {
    ShapeStats s;
    if (shape.IsNull()) {
        return s;
    }
    s.solids = countOf(shape, TopAbs_SOLID);
    s.shells = countOf(shape, TopAbs_SHELL);
    s.faces = countOf(shape, TopAbs_FACE);
    s.edges = countOf(shape, TopAbs_EDGE);
    s.vertices = countOf(shape, TopAbs_VERTEX);

    GProp_GProps vprops;
    BRepGProp::VolumeProperties(shape, vprops);
    s.volume = vprops.Mass();

    GProp_GProps sprops;
    BRepGProp::SurfaceProperties(shape, sprops);
    s.area = sprops.Mass();

    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, /*useTriangulation*/ false, /*useShapeTolerance*/ false);
    if (!box.IsVoid()) {
        box.Get(s.bbox[0], s.bbox[1], s.bbox[2], s.bbox[3], s.bbox[4], s.bbox[5]);
    }

    BRepCheck_Analyzer analyzer(shape);
    s.valid = analyzer.IsValid();
    return s;
}

MassProperties massProperties(const TopoDS_Shape& shape, double densityGPerCm3) {
    MassProperties out;
    if (shape.IsNull()) {
        return out;
    }
    GProp_GProps vprops;
    BRepGProp::VolumeProperties(shape, vprops);
    GProp_GProps sprops;
    BRepGProp::SurfaceProperties(shape, sprops);
    out.area = sprops.Mass();
    out.volume = vprops.Mass();
    out.hasVolume = out.volume > 1e-9;
    if (!out.hasVolume) {
        out.volume = 0.0;
        return out;
    }
    // GProp works at unit density: "mass" is the volume in mm³ and the inertia is in mm⁵.
    // 1 g/cm³ = 1e-3 g/mm³.
    const double k = std::max(densityGPerCm3, 0.0) * 1e-3;
    out.mass = out.volume * k;
    out.centre = vprops.CentreOfMass();
    const gp_Mat m = vprops.MatrixOfInertia(); // already about the centre of mass
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            out.inertia[r][c] = m.Value(r + 1, c + 1) * k;
        }
    }
    const GProp_PrincipalProps pp = vprops.PrincipalProperties();
    double i1 = 0.0, i2 = 0.0, i3 = 0.0;
    pp.Moments(i1, i2, i3);
    auto dir = [](const gp_Vec& v, const gp_Dir& fallback) {
        return v.Magnitude() > 1e-12 ? gp_Dir(v) : fallback;
    };
    std::array<std::pair<double, gp_Dir>, 3> moments = {{{i1 * k, dir(pp.FirstAxisOfInertia(), gp::DX())},
                                                          {i2 * k, dir(pp.SecondAxisOfInertia(), gp::DY())},
                                                          {i3 * k, dir(pp.ThirdAxisOfInertia(), gp::DZ())}}};
    std::stable_sort(moments.begin(), moments.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (int a = 0; a < 3; ++a) {
        out.principal[a] = moments[a].first;
        out.axes[a] = moments[a].second;
    }
    return out;
}

} // namespace bl::kernel
