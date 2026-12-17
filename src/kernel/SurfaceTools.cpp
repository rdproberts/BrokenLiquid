#include "kernel/Surfaces.h"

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
#include <BRep_Tool.hxx>
#include <GeomLib.hxx>
#include <Geom_BezierSurface.hxx>
#include <Geom_BoundedSurface.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Solid.hxx>

#include <algorithm>
#include <cmath>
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

// Two rails leave the ends open. Join the nearer pair of ends at each side.
void closeRails(std::vector<TopoDS_Edge>& edges) {
    const auto ends = [](const TopoDS_Edge& edge) {
        return std::pair{BRep_Tool::Pnt(TopExp::FirstVertex(edge)),
                         BRep_Tool::Pnt(TopExp::LastVertex(edge))};
    };
    auto [a, b] = ends(edges[0]);
    auto [c, d] = ends(edges[1]);
    if (a.Distance(c) + b.Distance(d) > a.Distance(d) + b.Distance(c)) {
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

NamedShape fillSurface(std::vector<TopoDS_Edge> edges, const std::vector<TopoDS_Face>& supports,
                       const std::vector<gp_Pnt>& points, const std::vector<TopoDS_Edge>& guides,
                       bool boundary, const std::string& key) {
    if (boundary && (edges.size() < 2 || edges.size() > 4)) {
        throw std::runtime_error("Choose two to four boundary curves.");
    }
    if (boundary && edges.size() == 2) {
        if (BRep_Tool::IsClosed(edges.front()) && BRep_Tool::IsClosed(edges.back()) && supports.empty()) {
            return loftedSurface({surfaceSection({edges[0]}, {"Rail"}), surfaceSection({edges[1]}, {"End"})},
                                 false, key);
        }
        closeRails(edges);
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
        throw std::runtime_error("The surface cannot meet these constraints. Check tangency and guides.");
    }
    return singleFace(TopoDS::Face(fill.Shape()), key);
}

NamedShape knit(const std::vector<NamedShape>& sheets, double tolerance, bool solid) {
    if (sheets.size() < 2 || !(tolerance > 0 && tolerance <= kModelLimit)) {
        throw std::runtime_error("Choose at least two sheets and enter a positive gap tolerance.");
    }
    BRepBuilderAPI_Sewing sew(tolerance);
    NamedShape result;
    for (const auto& sheet : sheets) {
        sew.Add(sheet.shape);
        result.faces.insert(result.faces.end(), sheet.faces.begin(), sheet.faces.end());
    }
    sew.Perform();
    result.shape = sew.SewedShape();
    if (result.isNull() || result.shape.ShapeType() != TopAbs_SHELL || sew.NbDeletedFaces()) {
        throw std::runtime_error("The sheets must meet edge to edge. Check the gap tolerance.");
    }
    if (solid) {
        if (!BRep_Tool::IsClosed(result.shape)) {
            throw std::runtime_error("The sheets leave an opening. Close it before making a solid.");
        }
        auto body = BRepBuilderAPI_MakeSolid(TopoDS::Shell(result.shape)).Solid();
        if (!BRepLib::OrientClosedSolid(body)) {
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
    return knit(parts, 1e-5, false);
}

NamedShape thicken(const NamedShape& sheet, double thickness, bool both, const std::string& key) {
    if (!(std::abs(thickness) > Precision::Confusion() && std::abs(thickness) <= kModelLimit)) {
        throw std::runtime_error("Enter a positive thickness.");
    }
    const auto side = [&](double distance, const std::string& prefix) {
        // Intersect the offset faces at a crease. Moving the old vertices
        // along averaged normals would change the wall thickness there.
        BRepOffset_MakeOffset op;
        op.Initialize(sheet.shape, distance, 1e-6, BRepOffset_Skin, false, false, GeomAbs_Intersection, true);
        op.MakeOffsetShape();
        if (!op.IsDone() || op.Shape().IsNull() || !isValid(op.Shape())) {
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
            const auto made = [&](const auto& shapes) {
                return std::any_of(shapes.begin(), shapes.end(), [&](const auto& s) { return face.IsSame(s); });
            };
            for (const auto& [source, name] : sheet.faces) {
                if (face.IsSame(source)) {
                    result.add(face, name);
                } else if (made(op.Generated(source)) || made(op.Modified(source))) {
                    result.add(face, prefix + "/Cap(" + name + ")");
                }
            }
            if (result.namesOf(face).empty()) {
                for (TopExp_Explorer e(sheet.shape, TopAbs_EDGE); e.More(); e.Next()) {
                    const auto edge = TopoDS::Edge(e.Current());
                    if (includes(face, edge) || made(op.Generated(edge))) {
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
    auto solid = fuse(front, back);
    if (solid.isNull()) {
        throw std::runtime_error("The two sides did not join. Try a smaller thickness.");
    }
    return solid;
}

} // namespace bl::kernel
