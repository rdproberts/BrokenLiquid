#include "kernel/Surfaces.h"
#include "kernel/Rails.h"

#include "kernel/Overlap.h"

#include <BRepLProp_SLProps.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRepTopAdaptor_FClass2d.hxx>
#include <Geom2d_Curve.hxx>
#include <Precision.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFill.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Convert_ParameterisationType.hxx>
#include <ElCLib.hxx>
#include <GeomConvert.hxx>
#include <GeomFill.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_Line.hxx>
#include <Geom_Circle.hxx>
#include <NCollection_HArray1.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace bl::kernel {
namespace {

NamedShape sheet(const TopoDS_Shape& shape, const std::string& name) {
    if (!isSurface(shape) || !BRepCheck_Analyzer(shape).IsValid()) {
        throw std::runtime_error("The surface is invalid. Check the curves and distances.");
    }
    NamedShape result;
    result.shape = shape;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        result.add(TopoDS::Face(it.Current()), name);
    }
    return result;
}

NamedShape sides(BRepBuilderAPI_MakeShape& op, const Section& section, const std::string& key) {
    auto result = sheet(op.Shape(), key + "/Sheet");
    for (const auto& [edge, source] : section.edges) {
        for (const auto& made : op.Generated(edge)) {
            for (auto& [face, name] : result.faces) {
                if (face.IsSame(made)) {
                    name = key + "/Side(" + source + ")";
                }
            }
        }
    }
    return result;
}

// Only keep the pieces incident to the starting rim. A partial intersection
// that still reaches the far rim is not an end condition.
NamedShape trimSheet(const NamedShape& full, const TopoDS_Shape& start, const TopoDS_Shape& end,
                     const TopoDS_Face& cutter) {
    NCollection_List<TopoDS_Shape> sheets, tools;
    sheets.Append(full.shape);
    tools.Append(cutter);
    BRepAlgoAPI_Splitter op;
    op.SetArguments(sheets);
    op.SetTools(tools);
    op.SetNonDestructive(true);
    op.Build();
    if (!op.IsDone()) {
        throw std::runtime_error("The end face could not split the extrusion.");
    }
    const auto touchesRim = [](const TopoDS_Shape& face, const TopoDS_Shape& rim) {
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            for (TopExp_Explorer e(rim, TopAbs_EDGE); e.More(); e.Next()) {
                if (it.Current().IsSame(e.Current())) {
                    return true;
                }
            }
        }
        return false;
    };
    BRepBuilderAPI_Sewing sew;
    NamedShape result;
    for (const auto& [face, name] : full.faces) {
        bool found = false;
        for (const auto& piece : op.Modified(face)) {
            if (piece.ShapeType() == TopAbs_FACE && touchesRim(piece, start) && !touchesRim(piece, end)) {
                result.add(TopoDS::Face(piece), name);
                sew.Add(piece);
                found = true;
            }
        }
        if (!found) {
            throw std::runtime_error("Choose an end face across the whole profile in the extrusion direction.");
        }
    }
    sew.Perform();
    result.shape = sew.SewedShape();
    for (auto& [face, name] : result.faces) {
        if (sew.IsModified(face)) {
            face = TopoDS::Face(sew.Modified(face));
        }
    }
    orientAsInShape(result);
    return result;
}

} // namespace

Section surfaceSection(const std::vector<TopoDS_Edge>& edges, const std::vector<std::string>& names) {
    std::string why;
    Section section;
    section.wire = pathWire(edges, &why);
    if (section.wire.IsNull() || edges.size() != names.size()) {
        throw std::runtime_error("Choose one connected chain of curves. " + why);
    }
    // Joining vertices may copy an edge, but keeps its underlying curve.
    for (TopExp_Explorer it(section.wire, TopAbs_EDGE); it.More(); it.Next()) {
        const auto edge = TopoDS::Edge(it.Current());
        double a, b;
        const auto curve = BRep_Tool::Curve(edge, a, b);
        for (size_t i = 0; i < edges.size(); ++i) {
            double c, d;
            if (edges[i].IsSame(edge) || (curve == BRep_Tool::Curve(edges[i], c, d) && a == c && b == d)) {
                section.edges.emplace_back(edge, names[i]);
                break;
            }
        }
    }
    return section;
}

NamedShape planarSurface(const TopoDS_Wire& loop, const std::string& key) {
    if (!BRep_Tool::IsClosed(loop)) {
        throw std::runtime_error("Choose a closed loop of edges.");
    }
    BRepBuilderAPI_MakeFace op(loop, true);
    if (!op.IsDone()) {
        throw std::runtime_error("The loop must lie in a plane.");
    }
    return sheet(BRepBuilderAPI_Copy(op.Face()).Shape(), key);
}

NamedShape extrudedSurface(const Section& profile, const gp_Dir& normal, double depth, double back,
                           const TopoDS_Face& limit, const std::string& key) {
    if (!(back >= 0 && back <= kModelLimit) || (limit.IsNull() && !(depth > 0 && depth <= kModelLimit))) {
        throw std::runtime_error("Enter a positive depth and a second depth of zero or more.");
    }
    TopoDS_Face cutter;
    if (!limit.IsNull()) {
        Bnd_Box bounds;
        BRepBndLib::Add(profile.wire, bounds);
        BRepBndLib::Add(limit, bounds);
        depth = std::sqrt(bounds.SquareExtent()) + 1;
        const gp_Pnt centre((bounds.CornerMax().XYZ() + bounds.CornerMin().XYZ()) / 2);
        if (const auto plane = planeOfFace(limit)) {
            const double cosine = std::abs(plane->Axis().Direction().Dot(normal));
            if (cosine < 1e-8) {
                throw std::runtime_error("The end face is parallel to the extrusion direction.");
            }
            depth /= cosine;
        }
        cutter = extendedFace(limit, centre, 3 * depth);
    }
    gp_Trsf shift;
    shift.SetTranslation(-back * gp_Vec(normal));
    const TopLoc_Location placement(shift);
    Section from = profile;
    from.wire.Move(placement);
    for (auto& [edge, name] : from.edges) {
        edge.Move(placement);
    }
    BRepPrimAPI_MakePrism op(from.wire, gp_Vec(normal) * (depth + back), true);
    const auto result = sides(op, from, key);
    return limit.IsNull() ? result : trimSheet(result, op.FirstShape(), op.LastShape(), cutter);
}

NamedShape revolvedSurface(const Section& profile, const gp_Ax1& axis, double degrees, const std::string& key) {
    if (!(degrees > 0 && degrees <= 360)) {
        throw std::runtime_error("Choose an angle above zero and at most 360 degrees.");
    }
    BRepPrimAPI_MakeRevol op(profile.wire, axis, degrees * std::numbers::pi / 180, true);
    return sides(op, profile, key);
}

NamedShape sweptSurface(const Section& profile, const TopoDS_Wire& path, const std::optional<gp_Ax2>& fixed,
                        const std::string& key) {
    BRepOffsetAPI_MakePipeShell op(path);
    if (fixed) {
        op.SetMode(*fixed);
    } else if (isHelix(path)) {
        op.SetMode(true); // the frame of the curve itself: the profile stays as it is to the axis
    }
    op.SetTransitionMode(BRepBuilderAPI_RightCorner);
    op.Add(profile.wire);
    op.Build();
    if (!op.IsDone()) {
        throw std::runtime_error("The sweep failed. Check the profile and the path.");
    }
    return sides(op, profile, key);
}

NamedShape loftedSurface(const std::vector<Section>& sections, bool ruled, const std::string& key,
                         const std::vector<TopoDS_Wire>& rails) {
    if (sections.size() < 2) {
        throw std::runtime_error("Choose at least two sections for the loft.");
    }
    if (ruled && !rails.empty()) {
        throw std::runtime_error("Straight spans cannot follow rails.");
    }
    std::vector<TopoDS_Wire> wires;
    for (const auto& section : sections) {
        wires.push_back(section.wire);
    }
    for (int steps = 8;; steps *= 2) {
        std::string why;
        const auto through = rails.empty() ? wires : sectionsAlong(wires, rails, steps, &why);
        if (through.empty()) {
            throw std::runtime_error("The loft cannot follow the rails: " + why + ".");
        }
        BRepOffsetAPI_ThruSections op(false, ruled, 1e-6);
        op.SetMutableInput(false);
        op.CheckCompatibility(rails.empty());
        for (const auto& wire : through) {
            op.AddWire(wire);
        }
        op.Build();
        if (!op.IsDone()) {
            throw std::runtime_error("The loft failed. Check the section order and shapes.");
        }
        if (rails.empty()) {
            return sides(op, sections.front(), key);
        }
        // Matching the profiles to each other may have cut or copied the first one's edges.
        Section first;
        first.wire = through.front();
        std::vector<TopoDS_Edge> own;
        for (const auto& [edge, name] : sections.front().edges) {
            own.push_back(edge);
        }
        const std::vector<int> from = liesOn(first.wire, own);
        size_t k = 0;
        for (BRepTools_WireExplorer it(first.wire); it.More(); it.Next(), ++k) {
            if (k < from.size() && from[k] >= 0) {
                first.edges.emplace_back(it.Current(), sections.front().edges[static_cast<size_t>(from[k])].second);
            }
        }
        const auto result = sides(op, first, key);
        if (railGap(result.shape, wires, rails) <= 0.01) {
            return result;
        }
        if (steps >= 32) {
            throw std::runtime_error("The loft cannot follow the rails, whose bends are too tight for it.");
        }
    }
}

bool bendsTooMuch(const TopoDS_Face& face, double distance) {
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() == GeomAbs_Plane) {
        return false;
    }
    const double along = face.Orientation() == TopAbs_REVERSED ? -distance : distance;
    const auto folds = [&](double u, double v) {
        BRepLProp_SLProps props(surface, u, v, 2, 1e-9);
        if (!props.IsNormalDefined() || !props.IsCurvatureDefined()) {
            return false;
        }
        return along * props.MaxCurvature() > 1.0 - 1e-4 || along * props.MinCurvature() > 1.0 - 1e-4;
    };
    double u0 = 0.0, u1 = 0.0, v0 = 0.0, v1 = 0.0;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    const BRepTopAdaptor_FClass2d inside(face, Precision::PConfusion());
    constexpr int kSteps = 32;
    for (int i = 0; i < kSteps; ++i) {
        for (int k = 0; k < kSteps; ++k) {
            const double u = u0 + (u1 - u0) * (i + 0.5) / kSteps, v = v0 + (v1 - v0) * (k + 0.5) / kSteps;
            if (inside.Perform(gp_Pnt2d(u, v)) != TopAbs_OUT && folds(u, v)) {
                return true;
            }
        }
    }
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        double first = 0.0, last = 0.0;
        const auto line = BRep_Tool::CurveOnSurface(TopoDS::Edge(it.Current()), face, first, last);
        for (int i = 0; !line.IsNull() && i <= kSteps; ++i) {
            const gp_Pnt2d uv = line->Value(first + (last - first) * i / kSteps);
            if (folds(uv.X(), uv.Y())) {
                return true;
            }
        }
    }
    return false;
}

namespace {

// Offsetting approximates every edge. Makes those that run as a circle or a line does into one again, so that they have
// a radius or a direction. The parameters stay: each place on the edge is where it was.
void plainEdges(const TopoDS_Shape& shape) {
    BRep_Builder builder;
    for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        TopLoc_Location at;
        double first = 0.0, last = 0.0;
        const Handle(Geom_Curve) curve = BRep_Tool::Curve(edge, at, first, last);
        if (Handle(Geom_BSplineCurve)::DownCast(curve).IsNull() || !(last - first > 1e-9)) {
            continue;
        }
        const auto follows = [&](const Handle(Geom_Curve)& other) {
            for (int i = 0; i <= 64; ++i) {
                const double t = first + (last - first) * i / 64;
                if (curve->Value(t).Distance(other->Value(t)) > 1e-6) {
                    return false;
                }
            }
            return true;
        };
        const gp_Pnt a = curve->Value(first), b = curve->Value(first + (last - first) / 3.0), c = curve->Value(first + (last - first) * 2.0 / 3.0);
        const gp_Vec ab(a, b), ac(a, c), normal = ab.Crossed(ac);
        Handle(Geom_Curve) plain;
        if (normal.Magnitude() < 1e-9 * ab.Magnitude() * ac.Magnitude()) {
            if (ab.Magnitude() > 1e-9) {
                const gp_Dir along(ab);
                plain = new Geom_Line(a.Translated(gp_Vec(along) * -first), along);
            }
        } else {
            const double square = normal.SquareMagnitude();
            const gp_Vec out = (normal.Crossed(ab) * ac.SquareMagnitude() + ac.Crossed(normal) * ab.SquareMagnitude()) / (2.0 * square);
            const gp_Pnt centre = a.Translated(out);
            // A radius that was a round number is one again.
            const double radius = std::abs(out.Magnitude() - std::round(out.Magnitude() * 1e6) * 1e-6) < 5e-8 ? std::round(out.Magnitude() * 1e6) * 1e-6
                                                                                                              : out.Magnitude();
            gp_Ax2 axes(centre, gp_Dir(normal), gp_Dir(out.Reversed()));
            axes.Rotate(gp_Ax1(centre, axes.Direction()), -first); // `a` is at the angle `first`
            plain = new Geom_Circle(axes, radius);
        }
        if (!plain.IsNull() && follows(plain)) {
            builder.UpdateEdge(edge, plain, at, BRep_Tool::Tolerance(edge));
            builder.Range(edge, first, last);
        }
    }
}

} // namespace

NamedShape offsetSurface(const TopoDS_Face& face, double distance, const std::string& key) {
    if (!(std::abs(distance) <= kModelLimit)) {
        throw std::runtime_error("Choose a smaller offset distance.");
    }
    if (distance == 0) {
        return sheet(BRepBuilderAPI_Copy(face).Shape(), key);
    }
    // The library counts from the side the surface was made with, not the one the face shows.
    if (bendsTooMuch(TopoDS::Face(face.Oriented(TopAbs_FORWARD)), distance)) {
        throw std::runtime_error("The offset reaches the centre of a round there and would fold over. Reduce the distance or reverse the side.");
    }
    BRepOffsetAPI_MakeOffsetShape op;
    op.PerformBySimple(face, distance);
    if (op.IsDone()) {
        plainEdges(op.Shape());
    }
    if (!op.IsDone()) {
        throw std::runtime_error("The offset failed. Reduce the distance or reverse the side.");
    }
    return sheet(op.Shape(), key);
}

NamedShape ruledSurface(const TopoDS_Edge& edge, const TopoDS_Face& support, bool tangent,
                        const std::optional<gp_Dir>& direction, double length, const std::string& key) {
    if (!(std::abs(length) > 1e-7 && std::abs(length) <= kModelLimit)) {
        throw std::runtime_error("Choose a positive length.");
    }
    const auto prism = [&](const gp_Dir& dir) {
        return sheet(BRepPrimAPI_MakePrism(edge, gp_Vec(dir) * length, true).Shape(), key);
    };
    if (direction) {
        return prism(*direction);
    }
    double first, last;
    const auto uv = BRep_Tool::CurveOnSurface(edge, support, first, last);
    if (uv.IsNull()) {
        throw std::runtime_error("Choose a face next to the edge.");
    }
    const BRepAdaptor_Surface surface(support);
    const BRepAdaptor_Curve curve(edge);
    const auto ruling = [&](double u) {
        const auto p = uv->Value(u);
        gp_Pnt at;
        gp_Vec du, dv, along;
        surface.D1(p.X(), p.Y(), at, du, dv);
        gp_Vec n = du.Crossed(dv);
        if (support.Orientation() == TopAbs_REVERSED) {
            n.Reverse();
        }
        if (tangent) {
            curve.D1(u, at, along);
            if (edge.Orientation() == TopAbs_REVERSED) {
                along.Reverse();
            }
            n = along.Crossed(n);
        }
        return gp_Dir(n);
    };
    if (surface.GetType() == GeomAbs_Plane && (!tangent || curve.GetType() == GeomAbs_Line)) {
        return prism(ruling(first));
    }
    // On curved supports the outer rail follows the changing direction.
    constexpr int spans = 64;
    // A circle or an ellipse turned into a spline in the usual way has breaks in its speed, and a face made on
    // it could not be offset or thickened. So make one without them.
    Handle(Geom_BSplineCurve) round;
    if (curve.GetType() == GeomAbs_Circle || curve.GetType() == GeomAbs_Ellipse) {
        double from = 0, to = 0;
        const Handle(Geom_Curve) conic = BRep_Tool::Curve(edge, from, to);
        round = GeomConvert::CurveToBSplineCurve(new Geom_TrimmedCurve(conic, from, to), Convert_QuasiAngular);
        if (round->IsPeriodic()) {
            round->SetNotPeriodic();
        }
        if (round->Continuity() == GeomAbs_C0) {
            round.Nullify();
        }
    }
    const auto conicAt = [&](const gp_Pnt& p) {
        const double u = curve.GetType() == GeomAbs_Circle ? ElCLib::Parameter(curve.Circle(), p) : ElCLib::Parameter(curve.Ellipse(), p);
        return ElCLib::InPeriod(u, first - 1e-9, first - 1e-9 + 2 * std::numbers::pi);
    };
    Handle(NCollection_HArray1<gp_Pnt>) points = new NCollection_HArray1<gp_Pnt>(1, spans + 1);
    Handle(NCollection_HArray1<double>) params = new NCollection_HArray1<double>(1, spans + 1);
    for (int i = 0; i <= spans; ++i) {
        double u = first + (last - first) * i / spans, at = u;
        if (!round.IsNull()) {
            at = round->FirstParameter() + (round->LastParameter() - round->FirstParameter()) * i / spans;
            u = i == 0 ? first : i == spans ? last : conicAt(round->Value(at));
        }
        points->SetValue(i + 1, curve.Value(u).Translated(gp_Vec(ruling(u)) * length));
        params->SetValue(i + 1, at);
    }
    GeomAPI_Interpolate rail(points, params, false, 1e-8);
    rail.Perform();
    if (!rail.IsDone()) {
        throw std::runtime_error("The ruling folds over. Reduce its length.");
    }
    if (!round.IsNull()) {
        return sheet(BRepBuilderAPI_MakeFace(GeomFill::Surface(round, rail.Curve()), 1e-7).Face(), key);
    }
    const auto base = TopoDS::Edge(BRepBuilderAPI_Copy(edge).Shape().Oriented(TopAbs_FORWARD));
    return sheet(BRepFill::Face(base, BRepBuilderAPI_MakeEdge(rail.Curve()).Edge()), key);
}

} // namespace bl::kernel
