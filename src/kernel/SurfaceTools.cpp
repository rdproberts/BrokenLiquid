#include "kernel/Surfaces.h"

#include "kernel/Overlap.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepLib.hxx>
#include <BRepOffsetAPI_MakeFilling.hxx>
#include <BRepOffset_MakeOffset.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomLib.hxx>
#include <Geom2d_Curve.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_BezierSurface.hxx>
#include <Geom_BoundedSurface.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_Array2.hxx>
#include <NCollection_HArray1.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <GeomLProp_SLProps.hxx>
#include <Geom_RectangularTrimmedSurface.hxx>
#include <Geom_Plane.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Circ.hxx>
#include <gp_Sphere.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <optional>
#include <stdexcept>

namespace bl::kernel {
namespace {

NamedShape singleFace(const TopoDS_Face& face, const std::string& key) {
    if (face.IsNull() || !isValid(face)) {
        throw std::runtime_error("The face folds over itself. Check the curves and constraints.");
    }
    const auto copy = TopoDS::Face(BRepBuilderAPI_Copy(face).Shape());
    return {copy, {{copy, key}}};
}

bool includes(const TopoDS_Face& face, const TopoDS_Edge& edge) {
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        if (edge.IsSame(it.Current())) {
            return true;
        }
    }
    return false;
}

// A straight triangular opening has sharp corners. A regular surface solver
// cannot match a wall there if the other two edges leave its plane. Let the
// cross derivative vanish at those vertices and lie in the wall between them.
TopoDS_Face tangentTriangle(const std::vector<TopoDS_Edge>& edges, const TopoDS_Face& support) {
    const BRepAdaptor_Surface wall(support);
    if (wall.GetType() != GeomAbs_Plane ||
        !std::all_of(edges.begin(), edges.end(), [](const auto& edge) {
            return BRepAdaptor_Curve(edge).GetType() == GeomAbs_Line;
        })) {
        return {};
    }
    const auto base = std::find_if(edges.begin(), edges.end(), [&](const auto& e) {
        return includes(support, e);
    });
    if (base == edges.end() || std::count_if(edges.begin(), edges.end(), [&](const auto& e) {
            return includes(support, e);
        }) != 1) {
        return {};
    }
    const auto a = BRep_Tool::Pnt(TopExp::FirstVertex(*base));
    const auto b = BRep_Tool::Pnt(TopExp::LastVertex(*base));
    const gp_Pnt mid((a.XYZ() + b.XYZ()) * 0.5);
    const gp_Vec across = gp_Vec(wall.Plane().Axis().Direction()).Crossed(gp_Vec(a, b)).Normalized();
    for (const auto& edge : edges) {
        const auto tip = BRep_Tool::Pnt(TopExp::FirstVertex(edge));
        const auto other = BRep_Tool::Pnt(TopExp::LastVertex(edge));
        const auto away = [&](const auto& p) {
            return p.Distance(a) > Precision::Confusion() && p.Distance(b) > Precision::Confusion();
        };
        if (!away(tip) && !away(other)) {
            continue;
        }
        const auto& c = away(tip) ? tip : other;
        const double reach = across.Dot(gp_Vec(mid, c));
        if (std::abs(reach) < Precision::Confusion()) {
            return {};
        }
        NCollection_Array2<gp_Pnt> poles(1, 3, 1, 3);
        poles.SetValue(1, 1, a);
        poles.SetValue(2, 1, mid);
        poles.SetValue(3, 1, b);
        poles.SetValue(1, 2, a);
        poles.SetValue(2, 2, mid.Translated(across * reach));
        poles.SetValue(3, 2, b);
        for (int i = 1; i <= 3; ++i) {
            poles.SetValue(i, 3, c);
        }
        return BRepBuilderAPI_MakeFace(new Geom_BezierSurface(poles), Precision::Confusion()).Face();
    }
    return {};
}

// The direction the support goes on in past its edge, at the edge's parameter `t`.
gp_Vec onwards(const TopoDS_Edge& edge, const TopoDS_Face& support, double t) {
    double first = 0.0, last = 0.0;
    const auto line = BRep_Tool::CurveOnSurface(edge, support, first, last);
    if (line.IsNull()) {
        throw std::runtime_error("Each tangent face must share a boundary edge.");
    }
    gp_Pnt2d uv;
    gp_Vec2d side;
    line->D1(t, uv, side);
    gp_Pnt p;
    gp_Vec du, dv;
    BRep_Tool::Surface(support)->D1(uv.X(), uv.Y(), p, du, dv);
    const gp_Vec normal = du.Crossed(dv), along = du * side.X() + dv * side.Y();
    // The face is on the left of its edges, seen from its side.
    gp_Vec out = along.Crossed(normal);
    for (TopExp_Explorer it(support.Oriented(TopAbs_FORWARD), TopAbs_EDGE); it.More(); it.Next()) {
        if (edge.IsSame(it.Current())) {
            if (it.Current().Orientation() == TopAbs_REVERSED) {
                out.Reverse();
            }
            break;
        }
    }
    if (out.Magnitude() < 1e-12) {
        throw std::runtime_error("The surface ends in a point here. Choose another edge.");
    }
    return out.Normalized();
}

// A round opening whose wall leans the same all round: the cap of a ball meets it smoothly. The surface
// solver makes a spike there, or finds nothing where the wall stands upright.
TopoDS_Face roundCap(const std::vector<TopoDS_Edge>& edges, const std::vector<TopoDS_Face>& supports) {
    std::optional<gp_Circ> rim;
    std::optional<gp_Dir> up;
    double lean = 0.0;
    for (const TopoDS_Edge& edge : edges) {
        const BRepAdaptor_Curve curve(edge);
        const auto support = std::find_if(supports.begin(), supports.end(), [&](const auto& f) { return includes(f, edge); });
        if (curve.GetType() != GeomAbs_Circle || support == supports.end()) {
            return {};
        }
        const gp_Circ circle = curve.Circle();
        if (!rim) {
            rim = circle;
        } else if (rim->Location().Distance(circle.Location()) > 1e-6 || std::abs(rim->Radius() - circle.Radius()) > 1e-6 ||
                   !rim->Axis().IsParallel(circle.Axis(), 1e-6)) {
            return {};
        }
        for (int i = 0; i <= 8; ++i) {
            const double t = curve.FirstParameter() + (curve.LastParameter() - curve.FirstParameter()) * i / 8;
            const gp_Vec on = onwards(edge, *support, t), in = gp_Vec(curve.Value(t), rim->Location()).Normalized();
            if (!up) {
                up = on.Dot(gp_Vec(rim->Axis().Direction())) < 0.0 ? rim->Axis().Direction().Reversed() : rim->Axis().Direction();
                lean = std::asin(std::clamp(on.Dot(in), -1.0, 1.0));
            }
            if ((on - gp_Vec(*up) * std::cos(lean) - in * std::sin(lean)).Magnitude() > 1e-4) {
                return {};
            }
        }
    }
    constexpr double kSteepest = 80.0 * std::numbers::pi / 180.0;
    if (!rim || lean < -kSteepest || lean > std::numbers::pi / 2 - 1e-6) {
        return {};
    }
    const double radius = rim->Radius() / std::cos(lean);
    const gp_Pnt centre = rim->Location().Translated(gp_Vec(*up) * (-rim->Radius() * std::tan(lean)));
    const gp_Ax3 axes(centre, *up, gp_Dir(gp_Vec(rim->Location(), BRepAdaptor_Curve(edges.front()).Value(BRepAdaptor_Curve(edges.front()).FirstParameter()))));
    return BRepBuilderAPI_MakeFace(gp_Sphere(axes, radius), 0.0, 2.0 * std::numbers::pi, lean, std::numbers::pi / 2).Face();
}

// Between two rails, setting off from each the way its tangent face goes on; the sides follow from that.
TopoDS_Face tangentBridge(const std::vector<TopoDS_Edge>& rails, const std::vector<TopoDS_Face>& supports, bool opposite) {
    const BRepAdaptor_Curve one(rails[0]), two(rails[1]);
    const double a0 = one.FirstParameter(), a1 = one.LastParameter();
    double b0 = two.FirstParameter(), b1 = two.LastParameter();
    if (opposite) {
        std::swap(b0, b1);
    }
    std::array<TopoDS_Face, 2> beside;
    for (size_t i = 0; i < 2; ++i) {
        const auto it = std::find_if(supports.begin(), supports.end(), [&](const auto& f) { return includes(f, rails[i]); });
        beside[i] = it == supports.end() ? TopoDS_Face() : *it;
    }
    const int rows = beside[0].IsNull() || beside[1].IsNull() ? 3 : 4;
    // The four (three) points across at each place along.
    const auto across = [&](double s) {
        const double ta = a0 + (a1 - a0) * s, tb = b0 + (b1 - b0) * s;
        const gp_Pnt from = one.Value(ta), to = two.Value(tb);
        const gp_Vec chord(from, to);
        const double length = chord.Magnitude();
        std::vector<gp_Pnt> poles{from};
        // As long as makes it an arc where both sides set off alike.
        const auto handle = [&](const TopoDS_Edge& rail, const TopoDS_Face& face, double t, const gp_Vec& way) {
            const gp_Vec on = onwards(rail, face, t);
            const double turned = length > 1e-9 ? std::clamp(on.Dot(way) / length, -0.5, 1.0) : 1.0;
            return on * (length * (rows == 4 ? 2.0 / 3.0 / (1.0 + turned) : 0.5 / std::max(turned, 0.5)));
        };
        if (!beside[0].IsNull()) {
            poles.push_back(from.Translated(handle(rails[0], beside[0], ta, chord)));
        }
        if (!beside[1].IsNull()) {
            poles.push_back(to.Translated(handle(rails[1], beside[1], tb, chord.Reversed())));
        }
        poles.push_back(to);
        return poles;
    };
    for (int spans = 8; spans <= 256; spans *= 2) {
        std::vector<Handle(Geom_BSplineCurve)> lines;
        for (int r = 0; r < rows; ++r) {
            Handle(NCollection_HArray1<gp_Pnt>) points = new NCollection_HArray1<gp_Pnt>(1, spans + 1);
            Handle(NCollection_HArray1<double>) places = new NCollection_HArray1<double>(1, spans + 1);
            for (int i = 0; i <= spans; ++i) {
                points->SetValue(i + 1, across(static_cast<double>(i) / spans)[static_cast<size_t>(r)]);
                places->SetValue(i + 1, static_cast<double>(i) / spans);
            }
            GeomAPI_Interpolate line(points, places, false, 1e-9);
            line.Perform();
            if (!line.IsDone()) {
                return {};
            }
            lines.push_back(line.Curve());
        }
        double off = 0.0;
        for (int i = 0; i < spans; ++i) {
            const double s = (i + 0.5) / spans;
            const auto want = across(s);
            for (int r = 0; r < rows; ++r) {
                off = std::max(off, lines[static_cast<size_t>(r)]->Value(s).Distance(want[static_cast<size_t>(r)]));
            }
        }
        if (off > 1e-6 && spans < 256) {
            continue;
        }
        if (off > 1e-3) {
            return {};
        }
        const int n = lines.front()->NbPoles();
        NCollection_Array2<gp_Pnt> poles(1, n, 1, rows);
        for (int r = 0; r < rows; ++r) {
            for (int i = 1; i <= n; ++i) {
                poles.SetValue(i, r + 1, lines[static_cast<size_t>(r)]->Pole(i));
            }
        }
        NCollection_Array1<double> ends(1, 2);
        ends.SetValue(1, 0.0);
        ends.SetValue(2, 1.0);
        NCollection_Array1<int> times(1, 2);
        times.SetValue(1, rows);
        times.SetValue(2, rows);
        const Handle(Geom_BSplineSurface) surface = new Geom_BSplineSurface(
            poles, lines.front()->Knots(), ends, lines.front()->Multiplicities(), times, lines.front()->Degree(), rows - 1);
        return BRepBuilderAPI_MakeFace(surface, Precision::Confusion()).Face();
    }
    return {};
}

// The ends of a rail, in the direction of its curve.
std::pair<gp_Pnt, gp_Pnt> endsOf(const TopoDS_Edge& edge) {
    const BRepAdaptor_Curve curve(edge);
    return {curve.Value(curve.FirstParameter()), curve.Value(curve.LastParameter())};
}

// Two rails leave the ends open: joins them at each side.
void closeRails(std::vector<TopoDS_Edge>& edges, bool opposite) {
    const auto [a, b] = endsOf(edges[0]);
    auto [c, d] = endsOf(edges[1]);
    if (opposite) {
        std::swap(c, d);
    }
    if (a.Distance(c) > Precision::Confusion()) {
        edges.push_back(BRepBuilderAPI_MakeEdge(a, c).Edge());
    }
    if (b.Distance(d) > Precision::Confusion()) {
        edges.push_back(BRepBuilderAPI_MakeEdge(b, d).Edge());
    }
}

} // namespace

std::optional<std::array<double, 2>> railSpans(const TopoDS_Edge& a, const TopoDS_Edge& b) {
    if (BRep_Tool::IsClosed(a) || BRep_Tool::IsClosed(b)) {
        return {};
    }
    const auto [a0, a1] = endsOf(a);
    const auto [b0, b1] = endsOf(b);
    return std::array{a0.Distance(b0) + a1.Distance(b1), a0.Distance(b1) + a1.Distance(b0)};
}

NamedShape fillSurface(std::vector<TopoDS_Edge> edges, const std::vector<TopoDS_Face>& supports,
                       const std::vector<gp_Pnt>& points, const std::vector<TopoDS_Edge>& guides,
                       bool boundary, const std::string& key, std::optional<bool> opposite) {
    std::vector<TopoDS_Edge> rails; // two that are to be joined
    if (boundary && (edges.size() < 2 || edges.size() > 4)) {
        throw std::runtime_error("Choose two to four boundary curves.");
    }
    if (boundary && edges.size() == 2) {
        if (BRep_Tool::IsClosed(edges.front()) && BRep_Tool::IsClosed(edges.back()) && supports.empty()) {
            return loftedSurface({surfaceSection({edges[0]}, {"Rail"}), surfaceSection({edges[1]}, {"End"})},
                                 false, key);
        }
        rails = edges;
        if (!opposite) {
            const auto spans = railSpans(edges[0], edges[1]);
            opposite = spans && (*spans)[0] > (*spans)[1];
        }
        closeRails(edges, *opposite);
    }
    const auto wire = pathWire(edges);
    if (wire.IsNull() || !BRep_Tool::IsClosed(wire)) {
        throw std::runtime_error("Choose edges that meet in one closed loop.");
    }
    if (points.empty() && guides.empty() && supports.empty()) {
        BRepBuilderAPI_MakeFace flat(wire, true);
        if (flat.IsDone()) {
            return singleFace(flat.Face(), key);
        }
    }
    if (edges.size() == 3 && supports.size() == 1 && guides.empty() && points.empty()) {
        const auto patch = tangentTriangle(edges, supports.front());
        if (!patch.IsNull()) {
            return singleFace(patch, key);
        }
    }
    if (!boundary && !supports.empty() && points.empty() && guides.empty()) {
        const TopoDS_Face cap = roundCap(edges, supports);
        if (!cap.IsNull()) {
            return singleFace(cap, key);
        }
    }
    BRepOffsetAPI_MakeFilling fill;
    for (const auto& face : supports) {
        if (std::none_of(edges.begin(), edges.end(), [&](const auto& e) { return includes(face, e); })) {
            throw std::runtime_error("Each tangent face must share a boundary edge.");
        }
    }
    for (const auto& edge : edges) {
        TopoDS_Face support;
        for (const auto& face : supports) {
            if (includes(face, edge)) {
                if (!support.IsNull()) {
                    throw std::runtime_error("Choose just one tangent face per edge.");
                }
                support = face;
            }
        }
        if (support.IsNull()) {
            fill.Add(edge, GeomAbs_C0);
        } else {
            fill.Add(edge, support, GeomAbs_G1);
        }
    }
    for (const auto& point : points) {
        fill.Add(point);
    }
    for (const auto& guide : guides) {
        fill.Add(guide, GeomAbs_C0, false);
    }
    fill.Build();
    if (!fill.IsDone() || fill.G0Error() > 0.001 || (!supports.empty() && fill.G1Error() > 0.02)) {
        // Straight sides between two rails contradict the tangent faces unless these are level with them.
        if (rails.size() == 2 && !supports.empty() && points.empty() && guides.empty()) {
            const TopoDS_Face bridge = tangentBridge(rails, supports, *opposite);
            if (!bridge.IsNull()) {
                return singleFace(bridge, key);
            }
        }
        throw std::runtime_error("The surface cannot meet these constraints. Check tangency and guides.");
    }
    return singleFace(TopoDS::Face(fill.Shape()), key);
}

namespace {

// The widest gap between the edges that were sewn together.
double widestGap(const TopoDS_Shape& sewn) {
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> uses;
    TopExp::MapShapesAndAncestors(sewn, TopAbs_EDGE, TopAbs_FACE, uses);
    double widest = 0.0;
    for (int i = 1; i <= uses.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(uses.FindKey(i));
        if (uses(i).Extent() != 2 || uses(i).First().IsSame(uses(i).Last()) || BRep_Tool::Degenerated(edge)) {
            continue;
        }
        constexpr int kSteps = 200;
        std::array<std::vector<gp_Pnt>, 2> sides;
        size_t side = 0;
        for (const TopoDS_Shape& other : uses(i)) {
            const TopoDS_Face& face = TopoDS::Face(other);
            double first = 0.0, last = 0.0;
            const auto line = BRep_Tool::CurveOnSurface(edge, face, first, last);
            const auto surface = BRep_Tool::Surface(face);
            for (int k = 0; !line.IsNull() && k <= kSteps; ++k) {
                const gp_Pnt2d uv = line->Value(first + (last - first) * k / kSteps);
                sides[side].push_back(surface->Value(uv.X(), uv.Y()));
            }
            ++side;
        }
        if (sides[0].size() != sides[1].size()) {
            continue;
        }
        // To the nearest place on the other: the two may run at different paces.
        for (size_t k = 0; k < sides[0].size(); ++k) {
            double least = sides[0][k].Distance(sides[1][k]);
            for (size_t j = k > 12 ? k - 12 : 0; j + 1 < sides[1].size() && j < k + 12; ++j) {
                const gp_Vec along(sides[1][j], sides[1][j + 1]), to(sides[1][j], sides[0][k]);
                const double square = along.SquareMagnitude();
                const double t = square > 0.0 ? std::clamp(to.Dot(along) / square, 0.0, 1.0) : 0.0;
                least = std::min(least, (to - along * t).Magnitude());
            }
            widest = std::max(widest, least);
        }
    }
    return widest;
}

} // namespace

NamedShape knit(const std::vector<NamedShape>& sheets, double tolerance, bool solid, bool strict) {
    if (sheets.size() < 2 || !(tolerance > 0 && tolerance <= kModelLimit)) {
        throw std::runtime_error("Choose at least two sheets and enter a positive gap tolerance.");
    }
    if (strict) {
        std::vector<TopoDS_Shape> shapes;
        for (const auto& sheet : sheets) {
            shapes.push_back(sheet.shape);
        }
        if (sheetsOverlap(shapes)) {
            throw std::runtime_error("Two of the sheets lie on each other or cross. Trim them first, so that they meet only at their edges.");
        }
    }
    BRepBuilderAPI_Sewing sew(tolerance * (1.0 + 1e-6) + 1e-9); // edges just as far apart as is allowed are joined
    NamedShape result;
    for (const auto& sheet : sheets) {
        sew.Add(sheet.shape);
        result.faces.insert(result.faces.end(), sheet.faces.begin(), sheet.faces.end());
    }
    sew.Perform();
    result.shape = sew.SewedShape();
    if (result.isNull() || result.shape.ShapeType() != TopAbs_SHELL || sew.NbDeletedFaces()) {
        // What would join them, if a little more does.
        for (double more = 1.5 * tolerance; strict && sheets.size() <= 50 && more <= std::min(1.0, 1000.0 * tolerance); more *= 1.5) {
            BRepBuilderAPI_Sewing wider(more);
            for (const auto& sheet : sheets) {
                wider.Add(sheet.shape);
            }
            wider.Perform();
            const TopoDS_Shape joined = wider.SewedShape();
            if (!joined.IsNull() && joined.ShapeType() == TopAbs_SHELL && !wider.NbDeletedFaces()) {
                const double gap = widestGap(joined);
                if (gap > tolerance) {
                    char text[200];
                    std::snprintf(text, sizeof text, "The edges of the sheets are up to %.4g mm apart, more than the gap tolerance of %.4g mm. "
                                                     "Bring them closer or allow that much.", gap, tolerance);
                    throw std::runtime_error(text);
                }
                break;
            }
        }
        throw std::runtime_error("The sheets must meet edge to edge. Check the gap tolerance.");
    }
    if (strict) {
        if (const double gap = widestGap(result.shape); gap > 1.05 * tolerance + 1e-6) {
            char text[160];
            std::snprintf(text, sizeof text, "The edges are up to %.3g mm apart, more than the gap tolerance. Bring them closer or allow that much.", gap);
            throw std::runtime_error(text);
        }
    }
    if (solid) {
        if (!BRep_Tool::IsClosed(result.shape)) {
            throw std::runtime_error("The sheets leave an opening. Close it before making a solid.");
        }
        auto body = BRepBuilderAPI_MakeSolid(TopoDS::Shell(result.shape)).Solid();
        if (!BRepLib::OrientClosedSolid(body)) {
            throw std::runtime_error("The sheets do not enclose a solid.");
        }
        GProp_GProps volume, area;
        volumeProperties(body, volume);
        surfaceProperties(body, area);
        if (!(volume.Mass() > 1e-6 * std::pow(area.Mass(), 1.5)) || (strict && overlapsItself(body))) {
            throw std::runtime_error("The sheets do not enclose a solid.");
        }
        result.shape = body;
    }
    if (!isValid(result.shape)) {
        throw std::runtime_error("The join is invalid. Check for overlaps or reduce the gap tolerance.");
    }
    for (auto& [face, name] : result.faces) {
        if (sew.IsModifiedSubShape(face)) {
            face = TopoDS::Face(sew.ModifiedSubShape(face));
        }
    }
    orientAsInShape(result);
    return result;
}

NamedShape untrim(const TopoDS_Face& face, bool holesOnly, const std::string& key) {
    auto surface = BRep_Tool::Surface(face);
    TopoDS_Face result;
    if (holesOnly) {
        const auto outer = BRepTools::OuterWire(TopoDS::Face(face.Oriented(TopAbs_FORWARD)));
        BRepBuilderAPI_MakeFace op(surface, outer, true);
        if (op.IsDone()) {
            result = op.Face();
        }
    } else {
        double u0, u1, v0, v1;
        surface->Bounds(u0, u1, v0, v1);
        // Infinite directions have no natural end. Bound those by the picked face.
        double a, b, c, d;
        BRepTools::UVBounds(face, a, b, c, d);
        BRepBuilderAPI_MakeFace op(surface, Precision::IsInfinite(u0) ? a : u0,
                                   Precision::IsInfinite(u1) ? b : u1, Precision::IsInfinite(v0) ? c : v0,
                                   Precision::IsInfinite(v1) ? d : v1, Precision::Confusion());
        if (op.IsDone()) {
            result = op.Face();
        }
    }
    if (result.IsNull()) {
        throw std::runtime_error("This face cannot be untrimmed. Try filling only the holes.");
    }
    result.Orientation(face.Orientation());
    return singleFace(result, key);
}

namespace {

NamedShape continuation(const TopoDS_Edge& edge, const TopoDS_Face& face, double length,
                        const std::string& key) {
    double u0, u1, v0, v1, a, b, c, d;
    BRepTools::UVBounds(face, edge, u0, u1, v0, v1);
    BRepTools::UVBounds(face, a, b, c, d);
    const bool inU = u1 - u0 < Precision::PConfusion();
    const double start = inU ? u0 : v0;
    const bool after = std::abs(start - (inU ? b : d)) < Precision::PConfusion();
    if ((!inU && v1 - v0 > Precision::PConfusion()) ||
        (!after && std::abs(start - (inU ? a : c)) > Precision::PConfusion())) {
        throw std::runtime_error("Choose an edge along a surface parameter or use a straight extension.");
    }
    auto surface = BRep_Tool::Surface(face);
    gp_Pnt centre;
    gp_Vec du, dv;
    surface->D1((u0 + u1) / 2, (v0 + v1) / 2, centre, du, dv);
    const double speed = (inU ? du : dv).Magnitude();
    if (speed < Precision::Confusion()) {
        throw std::runtime_error("The surface ends in a point here. Choose another edge.");
    }
    double end = start + (after ? length : -length) / speed;
    if (inU ? surface->IsUPeriodic() : surface->IsVPeriodic()) {
        const double room = (inU ? surface->UPeriod() - (b - a) : surface->VPeriod() - (d - c)) * speed;
        if (length > room - Precision::Confusion()) {
            char text[160];
            std::snprintf(text, sizeof text, "The sheet would run round into itself: there is room for %.4g mm.", std::max(room, 0.0));
            throw std::runtime_error(text);
        }
    }
    if (auto bounded = Handle(Geom_BoundedSurface)::DownCast(surface->Copy())) {
        bounded->Bounds(a, b, c, d);
        const auto bound = [&]() { return inU ? (after ? b : a) : (after ? d : c); };
        const double extra = (after ? 1 : -1) * (end - bound()) * speed;
        if (extra > Precision::Confusion()) {
            GeomLib::ExtendSurfByLength(bounded, extra, 1, inU, after);
            bounded->Bounds(a, b, c, d);
            end = bound();
            surface = bounded;
        }
    }
    (inU ? (after ? u1 : u0) : (after ? v1 : v0)) = end;
    BRepBuilderAPI_MakeFace op(surface, u0, u1, v0, v1, Precision::Confusion());
    if (!op.IsDone()) {
        throw std::runtime_error("Reduce the distance or use a straight extension.");
    }
    return singleFace(op.Face(), key);
}

} // namespace

NamedShape extend(const NamedShape& sheet, const std::vector<TopoDS_Edge>& edges, double distance,
                  bool linear, const std::string& key) {
    if (edges.empty() || !(distance > 0 && distance <= kModelLimit)) {
        throw std::runtime_error("Choose free edges and enter a positive distance.");
    }
    std::vector<NamedShape> parts{sheet};
    for (const auto& edge : edges) {
        const auto faces = adjacentFaces(sheet.shape, edge);
        if (faces.size() != 1 || BRep_Tool::IsClosed(edge, faces.front())) {
            throw std::runtime_error("Choose free edges on the same sheet.");
        }
        const auto& face = faces.front();
        const auto name = key + "/Extend(" + edgeName(sheet, edge) + ")";
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            if (edge.IsSame(it.Current())) {
                const auto rim = TopoDS::Edge(it.Current());
                if (linear || BRepAdaptor_Surface(face).GetType() == GeomAbs_Plane) {
                    parts.push_back(ruledSurface(rim, face, true, {}, distance, name));
                } else {
                    parts.push_back(continuation(rim, face, distance, name));
                }
                break;
            }
        }
    }
    std::vector<TopoDS_Shape> shapes;
    for (const auto& part : parts) {
        shapes.push_back(part.shape);
    }
    if (sheetsOverlap(shapes)) {
        throw std::runtime_error("The extension would run into the sheet. Reduce the distance.");
    }
    return knit(parts, 1e-5, false);
}

namespace {

// The plane a freeform face lies in, with the normal its surface has; nothing if it is not flat.
std::optional<gp_Pln> flatFreeform(const TopoDS_Face& face) {
    const Handle(Geom_Surface) surface = BRep_Tool::Surface(face);
    auto spline = Handle(Geom_BSplineSurface)::DownCast(surface);
    if (const auto part = Handle(Geom_RectangularTrimmedSurface)::DownCast(surface); !part.IsNull()) {
        spline = Handle(Geom_BSplineSurface)::DownCast(part->BasisSurface());
    }
    if (spline.IsNull()) {
        return {};
    }
    double u0, u1, v0, v1;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    GeomLProp_SLProps middle(surface, (u0 + u1) / 2.0, (v0 + v1) / 2.0, 1, 1e-9);
    if (!middle.IsNormalDefined()) {
        return {};
    }
    const gp_Pln plane(middle.Value(), middle.Normal());
    for (int i = 1; i <= spline->NbUPoles(); ++i) { // the surface lies among its poles
        for (int k = 1; k <= spline->NbVPoles(); ++k) {
            if (plane.Distance(spline->Pole(i, k)) > 1e-7) {
                return {};
            }
        }
    }
    return plane;
}

// The sheet with planes for its freeform faces that are flat, as the sides of a straight loft are: those meet when they
// are moved, whatever the angles. Nothing when it has none.
std::optional<NamedShape> withPlanes(const NamedShape& sheet) {
    NamedShape out;
    TopoDS_Shell shell;
    BRep_Builder builder;
    builder.MakeShell(shell);
    bool changed = false;
    for (TopExp_Explorer it(sheet.shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face old = TopoDS::Face(it.Current());
        TopoDS_Face face = old;
        if (const auto plane = flatFreeform(old)) {
            builder.MakeFace(face, new Geom_Plane(*plane), Precision::Confusion());
            for (TopoDS_Iterator wire(old.Oriented(TopAbs_FORWARD)); wire.More(); wire.Next()) {
                builder.Add(face, wire.Value());
            }
            face.Orientation(old.Orientation());
            changed = true;
        }
        builder.Add(shell, face);
        for (const auto& name : sheet.namesOf(old)) {
            out.add(face, name);
        }
    }
    if (!changed) {
        return {};
    }
    shell.Closed(BRep_Tool::IsClosed(shell));
    out.shape = shell;
    return isValid(out.shape) ? std::optional(std::move(out)) : std::nullopt;
}

NamedShape thickened(const NamedShape& sheet, double thickness, bool both, const std::string& key);

} // namespace

NamedShape thicken(const NamedShape& sheet, double thickness, bool both, const std::string& key) {
    try {
        return thickened(sheet, thickness, both, key);
    } catch (const std::exception&) {
        if (const auto flat = withPlanes(sheet)) {
            try {
                return thickened(*flat, thickness, both, key);
            } catch (const std::exception&) { // the first reason is about the sheet as it is
            }
        }
        throw;
    }
}

namespace {

NamedShape thickened(const NamedShape& sheet, double thickness, bool both, const std::string& key) {
    if (!(std::abs(thickness) > Precision::Confusion() && std::abs(thickness) <= kModelLimit)) {
        throw std::runtime_error("Enter a positive thickness.");
    }
    const auto side = [&](double distance, const std::string& prefix) {
        for (TopExp_Explorer it(sheet.shape, TopAbs_FACE); it.More(); it.Next()) {
            if (bendsTooMuch(TopoDS::Face(it.Current()), distance)) {
                throw std::runtime_error("The thickness reaches the centre of a round in the sheet. Reduce the thickness or reverse the side.");
            }
        }
        // Intersect the offset faces at a crease. Moving the old vertices
        // along averaged normals would change the wall thickness there.
        // Where freeform faces cannot be extended until they meet, round the outside of the crease: the wall
        // has the same thickness everywhere there too.
        std::optional<BRepOffset_MakeOffset> attempt;
        bool made = false;
        for (const GeomAbs_JoinType join : {GeomAbs_Intersection, GeomAbs_Arc}) {
            BRepOffset_MakeOffset& op = attempt.emplace();
            op.Initialize(sheet.shape, distance, 1e-6, BRepOffset_Skin, false, false, join, true);
            try {
                op.MakeOffsetShape();
            } catch (const Standard_Failure&) {
                continue;
            }
            made = op.IsDone() && !op.Shape().IsNull() && isValid(op.Shape());
            if (made) {
                break;
            }
        }
        BRepOffset_MakeOffset& op = *attempt;
        if (!made) {
            throw std::runtime_error("The sheet cannot be thickened. Reduce the thickness or reverse the side.");
        }
        NamedShape result;
        TopExp_Explorer solids(op.Shape(), TopAbs_SOLID);
        if (!solids.More()) {
            throw std::runtime_error("The thickness does not enclose a solid.");
        }
        auto body = TopoDS::Solid(solids.Current());
        solids.Next();
        if (solids.More()) {
            throw std::runtime_error("Choose a single connected sheet to thicken.");
        }
        if (!BRepLib::OrientClosedSolid(body)) {
            throw std::runtime_error("The thickness does not enclose a solid.");
        }
        result.shape = body;
        for (TopExp_Explorer it(result.shape, TopAbs_FACE); it.More(); it.Next()) {
            const auto face = TopoDS::Face(it.Current());
            const auto has = [&](const auto& shapes) {
                return std::any_of(shapes.begin(), shapes.end(), [&](const auto& s) { return face.IsSame(s); });
            };
            for (const auto& [source, name] : sheet.faces) {
                if (face.IsSame(source)) {
                    result.add(face, name);
                } else if (has(op.Generated(source)) || has(op.Modified(source))) {
                    result.add(face, prefix + "/Cap(" + name + ")");
                }
            }
            if (result.namesOf(face).empty()) {
                for (TopExp_Explorer e(sheet.shape, TopAbs_EDGE); e.More(); e.Next()) {
                    const auto edge = TopoDS::Edge(e.Current());
                    if (includes(face, edge) || has(op.Generated(edge))) {
                        result.add(face, prefix + "/Rim(" + edgeName(sheet, edge) + ")");
                        break;
                    }
                }
            }
        }
        return result;
    };
    if (!both) {
        return side(thickness, key);
    }
    auto front = side(thickness / 2, key + "/Front");
    auto back = side(-thickness / 2, key + "/Back");
    // They share the sheet and nothing else.
    const double whole = std::abs(shapeVolume(front.shape)) + std::abs(shapeVolume(back.shape));
    const auto right = [whole](const NamedShape& s) {
        return !s.isNull() && TopExp_Explorer(s.shape, TopAbs_FACE).More() && std::abs(std::abs(shapeVolume(s.shape)) - whole) <= 1e-4 * whole;
    };
    auto solid = fuse(front, back);
    if (right(solid)) {
        return solid;
    }
    // A sheet that closes on itself, such as a tube, can get lost in the union: the faces of both but the sheet's
    // enclose the same.
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> middle;
    TopExp::MapShapes(sheet.shape, TopAbs_FACE, middle);
    BRep_Builder builder;
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    NamedShape joined;
    for (const NamedShape* half : {&front, &back}) {
        for (TopExp_Explorer it(half->shape, TopAbs_FACE); it.More(); it.Next()) {
            const auto face = TopoDS::Face(it.Current());
            if (middle.Contains(face)) {
                continue;
            }
            builder.Add(shell, face);
            for (const auto& name : half->namesOf(face)) {
                joined.add(face, name);
            }
        }
    }
    shell.Closed(BRep_Tool::IsClosed(shell));
    TopoDS_Solid body;
    builder.MakeSolid(body);
    builder.Add(body, shell);
    if (shell.Closed() && BRepLib::OrientClosedSolid(body)) {
        joined.shape = body;
        if (isValid(joined.shape) && right(joined)) {
            return joined;
        }
    }
    throw std::runtime_error("The two sides did not join. Try a smaller thickness, or thicken one side.");
}

} // namespace

} // namespace bl::kernel
