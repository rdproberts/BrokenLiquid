#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_Result.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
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
#include <cctype>
#include <cmath>
#include <map>
#include <sstream>

namespace bl::kernel {

namespace {
int countOf(const TopoDS_Shape& shape, TopAbs_ShapeEnum type) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> map;
    TopExp::MapShapes(shape, type, map);
    return map.Extent();
}
} // namespace

static ShapeStats statsOf(const TopoDS_Shape& shape) {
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

    BRepCheck_Analyzer analyzer(shape, true, true); // in parallel
    s.valid = analyzer.IsValid();
    return s;
}

bool isValid(const TopoDS_Shape& shape) { return BRepCheck_Analyzer(shape, true, true).IsValid(); }

namespace {

// "BRepCheck_SelfIntersectingWire" -> "self intersecting wire".
std::string statusText(BRepCheck_Status status) {
    std::ostringstream out;
    BRepCheck::Print(status, out);
    std::string raw = out.str();
    if (raw.rfind("BRepCheck_", 0) == 0) {
        raw = raw.substr(10);
    }
    std::string text;
    for (const char ch : raw) {
        if (ch == '\n' || ch == '\r') {
            continue;
        }
        if (std::isupper(static_cast<unsigned char>(ch)) && !text.empty()) {
            text += ' ';
        }
        text += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

} // namespace

static GeometryCheck checkOf(const TopoDS_Shape& shape, double smallEdge) {
    GeometryCheck out;
    if (shape.IsNull()) {
        return out;
    }
    out.solids = countOf(shape, TopAbs_SOLID);
    BRepCheck_Analyzer analyzer(shape, true, true); // in parallel
    out.valid = analyzer.IsValid();
    if (!out.valid) {
        std::map<std::string, int> counts;
        const std::pair<TopAbs_ShapeEnum, const char*> kinds[] = {
            {TopAbs_VERTEX, "Vertex"}, {TopAbs_EDGE, "Edge"},   {TopAbs_WIRE, "Wire"},
            {TopAbs_FACE, "Face"},     {TopAbs_SHELL, "Shell"}, {TopAbs_SOLID, "Solid"}};
        for (const auto& [type, label] : kinds) {
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> map;
            TopExp::MapShapes(shape, type, map);
            for (int i = 1; i <= map.Extent(); ++i) {
                const occ::handle<BRepCheck_Result>& r = analyzer.Result(map(i));
                if (r.IsNull()) {
                    continue;
                }
                auto note = [&](BRepCheck_Status status) {
                    if (status != BRepCheck_NoError) {
                        ++counts[std::string(label) + ": " + statusText(status)];
                    }
                };
                for (const BRepCheck_Status status : r->Status()) {
                    note(status);
                }
                for (r->InitContextIterator(); r->MoreShapeInContext(); r->NextShapeInContext()) {
                    for (const BRepCheck_Status status : r->StatusOnShape()) {
                        note(status);
                    }
                }
            }
        }
        for (const auto& [text, n] : counts) {
            out.faults.push_back(n > 1 ? text + " (" + std::to_string(n) + ")" : text);
        }
        if (out.faults.empty()) {
            out.faults.push_back("The shape is not valid");
        }
    }

    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, faces);
    for (int i = 1; i <= faces.Extent(); ++i) {
        const TopoDS_Edge edge = TopoDS::Edge(faces.FindKey(i));
        out.maxTolerance = std::max(out.maxTolerance, BRep_Tool::Tolerance(edge));
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        // A seam lists its face twice; an edge of a closed shell has two faces.
        if (out.solids > 0 && faces(i).Extent() == 1) {
            ++out.openEdges;
        }
        if (BRep_Tool::IsGeometric(edge) && GCPnts_AbscissaPoint::Length(BRepAdaptor_Curve(edge)) < smallEdge) {
            ++out.smallEdges;
        }
    }
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> others;
    TopExp::MapShapes(shape, TopAbs_VERTEX, others);
    for (int i = 1; i <= others.Extent(); ++i) {
        out.maxTolerance = std::max(out.maxTolerance, BRep_Tool::Tolerance(TopoDS::Vertex(others(i))));
    }
    others.Clear();
    TopExp::MapShapes(shape, TopAbs_FACE, others);
    for (int i = 1; i <= others.Extent(); ++i) {
        out.maxTolerance = std::max(out.maxTolerance, BRep_Tool::Tolerance(TopoDS::Face(others(i))));
    }
    return out;
}

static MassProperties massOf(const TopoDS_Shape& shape, double densityGPerCm3) {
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

// The modelling library can throw on a badly damaged shape (an imported one, say): the shape is
// then reported as not valid instead of the program ending.
ShapeStats computeStats(const TopoDS_Shape& shape) {
    try {
        return statsOf(shape);
    } catch (const Standard_Failure&) {
        ShapeStats s;
        s.valid = false;
        return s;
    }
}

GeometryCheck checkGeometry(const TopoDS_Shape& shape, double smallEdge) {
    try {
        return checkOf(shape, smallEdge);
    } catch (const Standard_Failure& e) {
        GeometryCheck out;
        out.valid = false;
        const std::string what = e.what() ? e.what() : "";
        out.faults.push_back("The check could not finish" + (what.empty() ? std::string(": the shape is badly damaged")
                                                                           : ": " + what));
        return out;
    }
}

MassProperties massProperties(const TopoDS_Shape& shape, double densityGPerCm3) {
    try {
        return massOf(shape, densityGPerCm3);
    } catch (const Standard_Failure&) {
        return {}; // no volume to report
    }
}

} // namespace bl::kernel
