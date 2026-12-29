#include "kernel/ShapeInfo.h"

#include "kernel/FaceIntegrals.h"
#include "kernel/Faults.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_Result.hxx>
#include <BRep_Tool.hxx>
#include <Geom2d_Curve.hxx>
#include <GeomBndLib_OtherSurface.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <BRepTools.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <TopExp_Explorer.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <Standard_ProgramError.hxx>
#include <TopoDS.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Vinert.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_Sinert.hxx>
#include <BRepGProp_Domain.hxx>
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
#include <vector>

namespace bl::kernel {

namespace {
int countOf(const TopoDS_Shape& shape, TopAbs_ShapeEnum type) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> map;
    TopExp::MapShapes(shape, type, map);
    return map.Extent();
}

constexpr double kLoose = 1.1e-4; // an edge or a corner with a wider tolerance may show in the volume

// Whether the fixed rule of the modelling library will do for a face: a plain surface with an outline of
// straight lines and conics.
bool isPlain(const TopoDS_Face& face) {
    switch (BRepAdaptor_Surface(face, false).GetType()) {
    case GeomAbs_Plane:
    case GeomAbs_Cylinder:
    case GeomAbs_Cone:
    case GeomAbs_Sphere:
    case GeomAbs_Torus: break;
    default: return false;
    }
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        for (TopExp_Explorer corner(it.Current(), TopAbs_VERTEX); corner.More(); corner.Next()) {
            if (BRep_Tool::Tolerance(TopoDS::Vertex(corner.Current())) > kLoose) {
                return false; // the outline may be open there
            }
        }
        double first = 0, last = 0;
        const Handle(Geom2d_Curve) curve = BRep_Tool::CurveOnSurface(TopoDS::Edge(it.Current()), face, first, last);
        if (curve.IsNull()) {
            continue;
        }
        switch (Geom2dAdaptor_Curve(curve, first, last).GetType()) {
        case GeomAbs_Line:
        case GeomAbs_Circle:
        case GeomAbs_Ellipse: break;
        default: return false;
        }
    }
    return true;
}

// The volume (or area) of `shape` face by face about one point: plain faces by the modelling library's
// fixed rule, the rest by integration of our own (FaceIntegrals.h).
void byFaces(const TopoDS_Shape& shape, GProp_GProps& props, bool volume) {
    std::vector<TopoDS_Face> plain, others;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        if (!volume || face.Orientation() == TopAbs_FORWARD || face.Orientation() == TopAbs_REVERSED) {
            (isPlain(face) ? plain : others).push_back(face);
        }
    }
    // Does an edge lie so far off its faces that it shows in the volume?
    const auto loose = [&shape] {
        for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
            if (BRep_Tool::Tolerance(TopoDS::Edge(it.Current())) > kLoose) {
                return true;
            }
        }
        return false;
    };
    if (others.empty() && !(volume && loose())) {
        volume ? BRepGProp::VolumeProperties(shape, props) : BRepGProp::SurfaceProperties(shape, props);
        return;
    }
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    const gp_Pnt at = box.IsVoid() ? gp_Pnt() : gp_Pnt((box.CornerMin().XYZ() + box.CornerMax().XYZ()) / 2);
    for (const TopoDS_Face& face : plain) {
        BRepGProp_Face surface(face);
        const bool natural = face.NbChildren() == 0;
        BRepGProp_Domain domain;
        if (!natural) {
            domain.Init(face);
        }
        if (volume) {
            props.Add(natural ? BRepGProp_Vinert(surface, at) : BRepGProp_Vinert(surface, domain, at));
        } else {
            props.Add(natural ? BRepGProp_Sinert(surface, at) : BRepGProp_Sinert(surface, domain, at));
        }
    }
    FaceIntegrals integrals(volume ? FaceIntegrals::Kind::Volume : FaceIntegrals::Kind::Area, at,
                            box.IsVoid() ? 1.0 : std::sqrt(box.SquareExtent()));
    for (const TopoDS_Face& face : others) {
        integrals.add(face);
        integrals.addGaps(face);
    }
    for (const TopoDS_Face& face : plain) {
        integrals.addGaps(face);
    }
    props.Add(integrals.properties());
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
    byFaces(shape, props, true);
}

void surfaceProperties(const TopoDS_Shape& shape, GProp_GProps& props) { byFaces(shape, props, false); }

static std::array<double, 6> boxOf(const TopoDS_Shape& shape) {
    std::array<double, 6> out{};
    Bnd_Box box;
    std::vector<TopoDS_Face> turned; // freeform profiles turned round an axis
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(it.Current()), false).GetType() == GeomAbs_SurfaceOfRevolution) {
            turned.push_back(TopoDS::Face(it.Current()));
        }
    }
    if (turned.empty()) {
        BRepBndLib::AddOptimal(shape, box, /*useTriangulation*/ false, /*useShapeTolerance*/ false);
    } else {
        // The library turns the corners of the box round the profile, which is millimetres too large
        // when the axis is not along one of the model's. Measured on the surface instead.
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face& face = TopoDS::Face(it.Current());
            Bnd_Box of;
            BRepBndLib::AddOptimal(face, of, false, false);
            const BRepAdaptor_Surface surface(face, false);
            if (surface.GetType() == GeomAbs_SurfaceOfRevolution && !of.IsVoid()) {
                double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
                BRepTools::UVBounds(face, u0, u1, v0, v1);
                const Bnd_Box seen = GeomBndLib_OtherSurface(surface).BoxOptimal(u0, u1, v0, v1, 0.0);
                if (!seen.IsVoid()) {
                    double a[6], b[6];
                    of.Get(a[0], a[1], a[2], a[3], a[4], a[5]);
                    seen.Get(b[0], b[1], b[2], b[3], b[4], b[5]);
                    of.SetVoid();
                    of.Update(std::max(a[0], b[0]), std::max(a[1], b[1]), std::max(a[2], b[2]), std::min(a[3], b[3]),
                              std::min(a[4], b[4]), std::min(a[5], b[5]));
                }
            }
            if (!of.IsVoid()) {
                double b[6];
                of.Get(b[0], b[1], b[2], b[3], b[4], b[5]);
                box.Update(b[0], b[1], b[2], b[3], b[4], b[5]);
            }
        }
    }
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

    s.bbox = boxOf(shape);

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

// What `query` gives. On a Mac a fault in the modelling library is an exception too, as the other failures are.
template <class Query>
static auto faultsAsFailures(const Query& query) {
#ifdef __APPLE__
    decltype(query()) result{};
    std::string what;
    if (!catchingFaults([&] { result = query(); }, &what)) {
        throw Standard_ProgramError(what.c_str());
    }
    return result;
#else
    return query();
#endif
}

// The modelling library can throw on a badly damaged shape (an imported one, say): the shape is
// then reported as not valid instead of the program ending.
ShapeStats computeStats(const TopoDS_Shape& shape) {
    try {
        return faultsAsFailures([&] { return statsOf(shape); });
    } catch (const Standard_Failure&) {
        ShapeStats s;
        s.valid = false;
        return s;
    }
}

double shapeVolume(const TopoDS_Shape& shape) {
    try {
        return faultsAsFailures([&] {
            GProp_GProps props;
            if (!shape.IsNull()) {
                volumeProperties(shape, props);
            }
            return props.Mass();
        });
    } catch (const Standard_Failure&) {
        return 0.0;
    }
}

double shapeArea(const TopoDS_Shape& shape) {
    try {
        return faultsAsFailures([&] {
            GProp_GProps props;
            if (!shape.IsNull()) {
                surfaceProperties(shape, props);
            }
            return props.Mass();
        });
    } catch (const Standard_Failure&) {
        return 0.0;
    }
}

std::array<double, 6> shapeBounds(const TopoDS_Shape& shape) {
    try {
        return shape.IsNull() ? std::array<double, 6>{} : faultsAsFailures([&] { return boxOf(shape); });
    } catch (const Standard_Failure&) {
        return {};
    }
}

GeometryCheck checkGeometry(const TopoDS_Shape& shape, double smallEdge) {
    try {
        return faultsAsFailures([&] { return checkOf(shape, smallEdge); });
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
