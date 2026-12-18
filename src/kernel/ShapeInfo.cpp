#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_Result.hxx>
#include <BRep_Tool.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_BezierCurve.hxx>
#include <Geom_BezierSurface.hxx>
#include <Geom_OffsetCurve.hxx>
#include <Geom_OffsetSurface.hxx>
#include <Geom_RectangularTrimmedSurface.hxx>
#include <Geom_SweptSurface.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <TopExp_Explorer.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <BRepBuilderAPI_NurbsConvert.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Vinert.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_Sinert.hxx>
#include <BRepGProp_Domain.hxx>
#include <BRepGProp_VinertGK.hxx>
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

bool isRational(const Handle(Geom_Curve)& c) {
    if (const auto b = Handle(Geom_BSplineCurve)::DownCast(c)) {
        return b->IsRational();
    }
    if (const auto b = Handle(Geom_BezierCurve)::DownCast(c)) {
        return b->IsRational();
    }
    if (const auto t = Handle(Geom_TrimmedCurve)::DownCast(c)) {
        return isRational(t->BasisCurve());
    }
    if (const auto o = Handle(Geom_OffsetCurve)::DownCast(c)) {
        return isRational(o->BasisCurve());
    }
    return false;
}

bool isRational(const Handle(Geom_Surface)& s) {
    if (const auto b = Handle(Geom_BSplineSurface)::DownCast(s)) {
        return b->IsURational() || b->IsVRational();
    }
    if (const auto b = Handle(Geom_BezierSurface)::DownCast(s)) {
        return b->IsURational() || b->IsVRational();
    }
    if (const auto t = Handle(Geom_RectangularTrimmedSurface)::DownCast(s)) {
        return isRational(t->BasisSurface());
    }
    if (const auto o = Handle(Geom_OffsetSurface)::DownCast(s)) {
        return isRational(o->BasisSurface());
    }
    if (const auto e = Handle(Geom_SweptSurface)::DownCast(s)) {
        return isRational(e->BasisCurve());
    }
    return false;
}

// Does any face lie on, or any edge run along, a rational curve or surface?
bool hasRational(const TopoDS_Shape& shape) {
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        TopLoc_Location loc;
        const Handle(Geom_Surface) s = BRep_Tool::Surface(TopoDS::Face(ex.Current()), loc);
        if (!s.IsNull() && isRational(s)) {
            return true;
        }
    }
    for (TopExp_Explorer ex(shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        double f = 0.0, l = 0.0;
        const Handle(Geom_Curve) c = BRep_Tool::Curve(TopoDS::Edge(ex.Current()), f, l);
        if (!c.IsNull() && isRational(c)) {
            return true;
        }
    }
    return false;
}

// Gauss-Kronrod can stall on rational spline patches, including the pole of
// a dome and the curved wall of a sweep with its section held parallel.
bool hasRationalPatch(const TopoDS_Shape& shape) {
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        TopLoc_Location location;
        const auto surface = BRep_Tool::Surface(TopoDS::Face(it.Current()), location);
        if (const auto patch = Handle(Geom_BSplineSurface)::DownCast(surface)) {
            if (patch->IsURational() || patch->IsVRational()) {
                return true;
            }
        }
    }
    return false;
}

bool swept(const TopoDS_Face& face) {
    const GeomAbs_SurfaceType type = BRepAdaptor_Surface(face, false).GetType();
    return type == GeomAbs_SurfaceOfExtrusion || type == GeomAbs_SurfaceOfRevolution;
}

// A face that is, or is bounded by, or sweeps, a spline of more than one span, such as a letter of
// text, its walls and the face it is raised from: the fixed Gauss rule takes too few points over
// it, worst at the spline's corners (off by percents).
bool isLongSpline(const TopoDS_Face& face) {
    constexpr int kManyKnots = 2;
    TopLoc_Location location;
    const auto patch = Handle(Geom_BSplineSurface)::DownCast(BRep_Tool::Surface(face, location));
    if (patch && (patch->NbUKnots() > kManyKnots || patch->NbVKnots() > kManyKnots)) {
        return true;
    }
    // A spline extruded or turned: the walls of extruded text.
    if (swept(face)) {
        const auto basis = BRepAdaptor_Surface(face, false).BasisCurve();
        if (basis->GetType() == GeomAbs_BSplineCurve && basis->NbKnots() > kManyKnots) {
            return true;
        }
    }
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        double first = 0, last = 0;
        const auto curve = Handle(Geom2d_BSplineCurve)::DownCast(
            BRep_Tool::CurveOnSurface(TopoDS::Edge(it.Current()), face, first, last));
        if (curve && curve->NbKnots() > kManyKnots) {
            return true;
        }
    }
    return false;
}

bool hasLongSpline(const TopoDS_Shape& shape) {
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        if (isLongSpline(TopoDS::Face(it.Current()))) {
            return true;
        }
    }
    return false;
}

constexpr double kAdaptive = 1e-9; // relative error of the adaptive integration

// The volume (or area) of `shape` face by face, as BRepGProp does it, about one point: faces that
// are, sweep or are bounded by splines of several spans by adaptive integration, the rest by the
// fixed rule. Measuring the whole shape adaptively, or span by span, can take seconds.
void byFaces(const TopoDS_Shape& shape, GProp_GProps& props, bool volume) {
    constexpr double kCareful = 1e-6; // relative error, far below the fixed rule's on these faces
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    const gp_Pnt at = box.IsVoid() ? gp_Pnt() : gp_Pnt((box.CornerMin().XYZ() + box.CornerMax().XYZ()) / 2);
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        TopoDS_Face face = TopoDS::Face(it.Current());
        if (volume && face.Orientation() != TopAbs_FORWARD && face.Orientation() != TopAbs_REVERSED) {
            continue;
        }
        const bool careful = isLongSpline(face);
        if (careful && swept(face)) {
            // The adaptive rule strays on extruded and turned splines (by percents, tens of percents
            // for the volume) but not on the same face as a spline patch.
            face = TopoDS::Face(BRepBuilderAPI_NurbsConvert(face, false).Shape());
        }
        BRepGProp_Face surface(face, careful);
        const bool natural = face.NbChildren() == 0;
        BRepGProp_Domain domain;
        if (!natural) {
            domain.Init(face);
        }
        if (!volume) {
            if (careful) {
                props.Add(natural ? BRepGProp_Sinert(surface, at, kCareful) : BRepGProp_Sinert(surface, domain, at, kCareful));
            } else {
                props.Add(natural ? BRepGProp_Sinert(surface, at) : BRepGProp_Sinert(surface, domain, at));
            }
        } else if (careful) {
            props.Add(natural ? BRepGProp_Vinert(surface, at, kCareful) : BRepGProp_Vinert(surface, domain, at, kCareful));
        } else {
            props.Add(natural ? BRepGProp_Vinert(surface, at) : BRepGProp_Vinert(surface, domain, at));
        }
    }
}
// Gauss-Kronrod by knot spans, face by face, about a point off the body. BRepGProp measures about a
// point near the middle; on a body symmetric about it a first moment comes to nothing, its relative
// error never gets small, and the integration splits until it gives up: a turned conic took 17 s
// for its volume instead of a tenth of a second.
void byFacesAdaptive(const TopoDS_Shape& shape, GProp_GProps& props) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    gp_Pnt at;
    if (!box.IsVoid()) {
        const gp_XYZ low = box.CornerMin().XYZ(), high = box.CornerMax().XYZ();
        at = gp_Pnt(low - (high - low) - gp_XYZ(1, 1, 1));
    }
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face face = TopoDS::Face(it.Current());
        if (face.Orientation() != TopAbs_FORWARD && face.Orientation() != TopAbs_REVERSED) {
            continue;
        }
        BRepGProp_Face surface(face, true);
        if (face.NbChildren() == 0) {
            props.Add(BRepGProp_VinertGK(surface, at, kAdaptive, true, true));
        } else {
            BRepGProp_Domain domain(face);
            props.Add(BRepGProp_VinertGK(surface, domain, at, kAdaptive, true, true));
        }
    }
}
} // namespace

void volumeProperties(const TopoDS_Shape& shape, GProp_GProps& props) {
    // Free sheets contribute area only, even in a compound with solids.
    if (TopExp_Explorer(shape, TopAbs_FACE, TopAbs_SOLID).More()) {
        for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
            GProp_GProps solid;
            volumeProperties(it.Current(), solid);
            props.Add(solid);
        }
        return;
    }
    if (!hasRational(shape)) {
        if (hasLongSpline(shape)) {
            byFaces(shape, props, true);
        } else {
            BRepGProp::VolumeProperties(shape, props);
        }
    } else if (hasRationalPatch(shape)) {
        BRepGProp::VolumeProperties(shape, props, kAdaptive);
    } else {
        // Gauss-Kronrod by knot spans: the plain adaptive integration of volume can stray further
        // than the fixed one on these.
        byFacesAdaptive(shape, props);
    }
}

void surfaceProperties(const TopoDS_Shape& shape, GProp_GProps& props) {
    if (hasRational(shape)) {
        BRepGProp::SurfaceProperties(shape, props, kAdaptive);
    } else if (hasLongSpline(shape)) {
        byFaces(shape, props, false);
    } else {
        BRepGProp::SurfaceProperties(shape, props);
    }
}

static std::array<double, 6> boxOf(const TopoDS_Shape& shape) {
    std::array<double, 6> out{};
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, /*useTriangulation*/ false, /*useShapeTolerance*/ false);
    if (!box.IsVoid()) {
        box.Get(out[0], out[1], out[2], out[3], out[4], out[5]);
    }
    return out;
}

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
    volumeProperties(shape, vprops);
    s.volume = vprops.Mass();

    GProp_GProps sprops;
    surfaceProperties(shape, sprops);
    s.area = sprops.Mass();

    const std::array<double, 6> box = boxOf(shape);
    std::copy(box.begin(), box.end(), s.bbox);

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
    volumeProperties(shape, vprops);
    GProp_GProps sprops;
    surfaceProperties(shape, sprops);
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

double shapeVolume(const TopoDS_Shape& shape) {
    try {
        GProp_GProps props;
        if (!shape.IsNull()) {
            volumeProperties(shape, props);
        }
        return props.Mass();
    } catch (const Standard_Failure&) {
        return 0.0;
    }
}

double shapeArea(const TopoDS_Shape& shape) {
    try {
        GProp_GProps props;
        if (!shape.IsNull()) {
            surfaceProperties(shape, props);
        }
        return props.Mass();
    } catch (const Standard_Failure&) {
        return 0.0;
    }
}

std::array<double, 6> shapeBounds(const TopoDS_Shape& shape) {
    try {
        return shape.IsNull() ? std::array<double, 6>{} : boxOf(shape);
    } catch (const Standard_Failure&) {
        return {};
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
