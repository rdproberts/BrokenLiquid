#include "kernel/Emboss.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFill.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopoDS_Shell.hxx>
#include <BRepLib.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Geom2dConvert.hxx>
#include <Geom2dConvert_ApproxCurve.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom2d_Line.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <ShapeFix_Face.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopAbs.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_Cylinder.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace bl::kernel {
namespace {

constexpr double kPi = std::numbers::pi;

// Where a point (x, y) of the sketch plane lands in another surface's (u, v):
// u = a x + b y + c, v = d x + e y + f.
struct Affine2d {
    double a = 1, b = 0, c = 0, d = 0, e = 1, f = 0;
    gp_Pnt2d operator()(const gp_Pnt2d& p) const { return {a * p.X() + b * p.Y() + c, d * p.X() + e * p.Y() + f}; }
};

// An edge of a face on the sketch plane, carried onto `surface` through `map`: straight lines stay
// lines of the surface's parameters, other curves move with their poles (exact for an affine map).
// It runs the way the edge's curve does, reversed if built the other way.
TopoDS_Edge mappedEdge(const TopoDS_Edge& edge, const TopoDS_Face& onPlane, const Handle(Geom_Surface)& surface,
                       const Affine2d& map) {
    double first = 0, last = 0;
    const Handle(Geom2d_Curve) curve = BRep_Tool::CurveOnSurface(edge, onPlane, first, last);
    if (curve.IsNull()) {
        return {};
    }
    TopoDS_Edge made;
    if (curve->IsKind(STANDARD_TYPE(Geom2d_Line))) {
        const gp_Pnt2d p = map(curve->Value(first)), q = map(curve->Value(last));
        if (p.Distance(q) < 1e-12) {
            return {};
        }
        const bool alongU = std::abs(p.Y() - q.Y()) < 1e-12, alongV = std::abs(p.X() - q.X()) < 1e-12;
        if (alongU || alongV) {
            // Along one parameter: the surface's own isoline (an exact arc or line, where a fitted
            // spline would be rational), running with that parameter.
            const double a = alongU ? p.X() : p.Y(), b = alongU ? q.X() : q.Y();
            const Handle(Geom_Curve) line3d = alongU ? surface->VIso(p.Y()) : surface->UIso(p.X());
            const Handle(Geom2d_Line) line2d = alongU ? new Geom2d_Line(gp_Pnt2d(0, p.Y()), gp_Dir2d(1, 0))
                                                      : new Geom2d_Line(gp_Pnt2d(p.X(), 0), gp_Dir2d(0, 1));
            made = BRepBuilderAPI_MakeEdge(line3d, std::min(a, b), std::max(a, b));
            BRep_Builder().UpdateEdge(made, line2d, surface, TopLoc_Location(), 1e-7);
            return b < a ? TopoDS::Edge(made.Reversed()) : made;
        }
        made = BRepBuilderAPI_MakeEdge(new Geom2d_Line(p, gp_Dir2d(gp_Vec2d(p, q))), surface, 0.0, p.Distance(q));
    } else {
        Handle(Geom2d_BSplineCurve) spline =
            Geom2dConvert::CurveToBSplineCurve(new Geom2d_TrimmedCurve(curve, first, last));
        for (int i = 1; i <= spline->NbPoles(); ++i) {
            spline->SetPole(i, map(spline->Pole(i)));
        }
        if (spline->IsRational()) {
            // Arcs come as rational splines, whose walls take far longer to measure and cut: a plain
            // spline within a hundredth of a micron of the parameters instead.
            Geom2dConvert_ApproxCurve plain(spline, 1e-8, GeomAbs_C2, 64, 8);
            if (plain.HasResult()) {
                spline = plain.Curve();
            }
        }
        made = BRepBuilderAPI_MakeEdge(spline, surface, spline->FirstParameter(), spline->LastParameter());
    }
    if (made.IsNull() || !BRepLib::BuildCurves3d(made, 1e-6, GeomAbs_C1, 5, 200)) {
        return {};
    }
    return made;
}

// A face on the sketch plane carried onto `surface`; `wires` gets its wires, outer one first.
TopoDS_Face mappedFace(const TopoDS_Face& face, const Handle(Geom_Surface)& surface, const Affine2d& map,
                       std::vector<TopoDS_Wire>* wiresOut = nullptr) {
    const TopoDS_Wire outer = BRepTools::OuterWire(face);
    std::vector<TopoDS_Wire> wires{outer};
    for (TopExp_Explorer it(face, TopAbs_WIRE); it.More(); it.Next()) {
        if (!it.Current().IsSame(outer)) {
            wires.push_back(TopoDS::Wire(it.Current()));
        }
    }
    std::optional<BRepBuilderAPI_MakeFace> maker;
    for (const TopoDS_Wire& wire : wires) {
        BRepBuilderAPI_MakeWire made;
        for (BRepTools_WireExplorer it(wire, face); it.More(); it.Next()) {
            TopoDS_Edge edge = mappedEdge(it.Current(), face, surface, map);
            if (edge.IsNull()) {
                return {};
            }
            edge.Orientation(TopAbs::Compose(edge.Orientation(), it.Current().Orientation()));
            made.Add(edge);
            if (!made.IsDone()) {
                return {};
            }
        }
        if (wiresOut) {
            wiresOut->push_back(made.Wire());
        }
        if (!maker) {
            maker.emplace(surface, made.Wire(), true);
        } else {
            maker->Add(made.Wire());
        }
        if (!maker->IsDone()) {
            return {};
        }
    }
    ShapeFix_Face fix(maker->Face());
    fix.Perform();
    return fix.Face();
}

// The direction a face's normal points at a point near its middle, as its orientation turns it.
std::pair<gp_Pnt, gp_Dir> normalOf(const TopoDS_Face& face) {
    double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    const BRepAdaptor_Surface s(face);
    gp_Pnt p;
    gp_Vec du, dv;
    s.D1((u0 + u1) / 2, (v0 + v1) / 2, p, du, dv);
    gp_Dir n(du.Crossed(dv));
    if (face.Orientation() == TopAbs_REVERSED) {
        n.Reverse();
    }
    return {p, n};
}

} // namespace

double embossVolume(const Profile& profile, const TopoDS_Face& face, double height) {
    double area = 0.0;
    for (const TopoDS_Face& region : profile.faces) {
        GProp_GProps props;
        BRepGProp::SurfaceProperties(region, props);
        area += std::abs(props.Mass());
    }
    const BRepAdaptor_Surface target(face);
    if (target.GetType() != GeomAbs_Cylinder) {
        return area * std::abs(height);
    }
    const auto [onFace, out] = normalOf(face);
    const gp_Ax1 axis = target.Cylinder().Axis();
    const gp_Vec toMiddle(axis.Location(), onFace), axial(axis.Direction());
    const bool shaft = gp_Vec(out).Dot(toMiddle - axial * toMiddle.Dot(axial)) > 0;
    const double r = target.Cylinder().Radius(), far = r + (shaft ? height : -height);
    return area * std::abs(far * far - r * r) / (2.0 * r); // the walls run straight out from the axis
}

NamedShape embossTool(const Profile& profile, const gp_Ax3& sketchPlane, const TopoDS_Face& face, double height,
                      const std::string& feature, std::string& error, double reach) {
    if (profile.empty()) {
        error = "The sketch has no closed shape to emboss.";
        return {};
    }
    if (std::abs(height) < 1e-6) {
        error = "The height is zero.";
        return {};
    }
    try {
        const BRepAdaptor_Surface target(face);
        const gp_Dir n = sketchPlane.Direction();
        const gp_Vec x(sketchPlane.XDirection()), y(sketchPlane.YDirection());
        const gp_Pnt o = sketchPlane.Location();
        // A little into the material for a raised shape, out of it for an engraving, so the
        // boolean meets no face flush.
        const double overlap = reach * std::clamp(0.05 * std::abs(height), 1e-3, 0.05);
        const double raise = height > 0 ? 1.0 : -1.0;
        const auto [onFace, out] = normalOf(face); // out of the material
        // On a cylinder: the two radii the shape reaches, and where the sketch lands on them.
        std::optional<gp_Ax3> round; // the axis, its x axis away from the sketch
        double lowRadius = 0, highRadius = 0;
        double endBelow = 0, endAbove = 0; // where the face ends along the axis
        double turnedFrom = 0, turnedTo = 0; // round the axis, all shapes together
        Affine2d map;
        std::optional<gp_Trsf> shift;
        // On a flat face: which way, and how far, the laid shape is thickened.
        gp_Dir towards;
        const double thickness = std::abs(height) + overlap;
        if (target.GetType() == GeomAbs_Plane) {
            const gp_Pln plane = target.Plane();
            if (std::abs(std::abs(plane.Axis().Direction().Dot(n)) - 1.0) > 1e-6) {
                error = "Sketch on a plane parallel to the face.";
                return {};
            }
            // The face's plane moved by the overlap, its axes those of the face.
            gp_Ax3 at = plane.Position();
            at.Translate(gp_Vec(out) * (-raise * overlap));
            shift.emplace();
            shift->SetTranslation(gp_Vec(n) * gp_Vec(o, at.Location()).Dot(gp_Vec(n)));
            towards = raise > 0 ? out : out.Reversed();
        } else if (target.GetType() == GeomAbs_Cylinder) {
            const gp_Cylinder cylinder = target.Cylinder();
            const gp_Dir t = cylinder.Axis().Direction();
            if (std::abs(t.Dot(n)) > 1e-6) {
                error = "Sketch on a plane along the cylinder's axis, such as one touching it.";
                return {};
            }
            const double radius = cylinder.Radius();
            const gp_Pnt l = cylinder.Location();
            const gp_Vec toMiddle(l, onFace), axial(t);
            const bool shaft = gp_Vec(out).Dot(toMiddle - axial * toMiddle.Dot(axial)) > 0;
            // Lengths across the sketch go round the cylinder from the line facing the sketch's
            // normal (u = pi on a surface whose x axis points away from it, so the shape stays clear of
            // the seam); lengths along the axis stay.
            const gp_Vec across = axial.Crossed(gp_Vec(n));
            // Laid at both radii it reaches, below and above the face (into the material by the
            // overlap), and joined by walls running straight out from the axis.
            const double far = radius + (shaft ? height : -height);
            const double near = far > radius ? radius - overlap : radius + overlap;
            if (std::min(far, near) < 1e-3) {
                error = shaft ? "The engraving is deeper than the shaft's radius."
                              : "The emboss is higher than the hole's radius.";
                return {};
            }
            round.emplace(l, t, n.Reversed());
            lowRadius = std::min(far, near);
            highRadius = std::max(far, near);
            double u0 = 0, u1 = 0;
            BRepTools::UVBounds(face, u0, u1, endBelow, endAbove);
            const gp_Vec from(l, o);
            map = {x.Dot(across) / radius, y.Dot(across) / radius, kPi + from.Dot(across) / radius,
                   x.Dot(axial), y.Dot(axial), from.Dot(axial)};
        } else {
            error = "Emboss on a flat or cylindrical face.";
            return {};
        }
        NamedShape tool;
        BRep_Builder builder;
        TopoDS_Compound all;
        builder.MakeCompound(all);
        for (const TopoDS_Face& region : profile.faces) {
            TopoDS_Shape solid;
            if (shift) {
                // On a flat face the sketch just moves along its normal, its arcs kept exact, and is
                // raised along the face's normal, which may point either way.
                const TopoDS_Face laid = TopoDS::Face(BRepBuilderAPI_Transform(region, *shift, true).Shape());
                BRepPrimAPI_MakePrism prism(laid, gp_Vec(towards) * thickness, true);
                if (prism.IsDone()) {
                    solid = prism.Shape();
                }
            } else {
                // Round a cylinder: the shape laid at both radii, joined by walls that run straight out
                // from the axis (plain planes and splines, where thickening makes rational ones that are
                // slow to cut and measure).
                std::vector<TopoDS_Wire> inner, outer;
                // A shape that comes near the seam of the surface is laid on one turned away from it.
                double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
                BRepTools::UVBounds(region, x0, x1, y0, y1);
                const gp_Pnt2d middle = map(gp_Pnt2d((x0 + x1) / 2, (y0 + y1) / 2));
                const double reach = (std::abs(map.a) * (x1 - x0) + std::abs(map.b) * (y1 - y0)) / 2;
                const double turn = std::abs(middle.X() - kPi) + reach > kPi - 0.05 ? middle.X() - kPi : 0.0;
                gp_Ax3 at = *round;
                at.Rotate(gp_Ax1(at.Location(), at.Direction()), turn);
                Affine2d onto = map;
                onto.c -= turn;
                const TopoDS_Face low = mappedFace(region, new Geom_CylindricalSurface(at, lowRadius), onto, &inner);
                const TopoDS_Face high = mappedFace(region, new Geom_CylindricalSurface(at, highRadius), onto, &outer);
                if (low.IsNull() || high.IsNull() || inner.size() != outer.size() ||
                    !BRepCheck_Analyzer(low).IsValid()) {
                    error = "The sketch could not be laid on the face.";
                    return {};
                }
                double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
                BRepTools::UVBounds(low, u0, u1, v0, v1);
                const bool first = turnedFrom == turnedTo;
                turnedFrom = first ? u0 + turn : std::min(turnedFrom, u0 + turn);
                turnedTo = first ? u1 + turn : std::max(turnedTo, u1 + turn);
                if (turnedTo - turnedFrom >= 2 * kPi - 1e-6 || u0 < 0 || u1 > 2 * kPi) {
                    error = "The sketch is wider than the cylinder is round.";
                    return {};
                }
                if (raise > 0 && (v0 < endBelow - 1e-4 || v1 > endAbove + 1e-4)) {
                    error = "Part of the sketch is off the face: move it onto the face.";
                    return {};
                }
                BRepBuilderAPI_Sewing sewing(1e-6);
                sewing.Add(low);
                sewing.Add(high);
                for (size_t w = 0; w < inner.size(); ++w) {
                    sewing.Add(BRepFill::Shell(inner[w], outer[w]));
                }
                sewing.Perform();
                BRepBuilderAPI_MakeSolid made;
                for (TopExp_Explorer it(sewing.SewedShape(), TopAbs_SHELL); it.More(); it.Next()) {
                    made.Add(TopoDS::Shell(it.Current()));
                }
                if (made.IsDone()) {
                    solid = made.Solid();
                }
            }
            if (solid.IsNull() || !BRepCheck_Analyzer(solid).IsValid()) {
                error = "The shape could not be made. Try a smaller height.";
                return {};
            }
            // The walls may come out facing in: turn such a solid so it encloses its volume.
            for (TopExp_Explorer it(solid, TopAbs_SOLID); it.More(); it.Next()) {
                TopoDS_Solid one = TopoDS::Solid(it.Current());
                GProp_GProps props;
                BRepGProp::VolumeProperties(one, props);
                if (props.Mass() < 0) {
                    // A new solid round the shell turned inside out: one whose orientation is plain
                    // forward, as booleans on compounds expect.
                    BRepBuilderAPI_MakeSolid remade;
                    for (TopExp_Explorer shell(one, TopAbs_SHELL); shell.More(); shell.Next()) {
                        remade.Add(TopoDS::Shell(shell.Current().Reversed()));
                    }
                    one = remade.Solid();
                }
                builder.Add(all, one);
            }
        }
        tool.shape = all;
        for (TopExp_Explorer it(all, TopAbs_FACE); it.More(); it.Next()) {
            tool.add(TopoDS::Face(it.Current()), feature + "/Emboss");
        }
        return tool;
    } catch (const Standard_Failure&) {
        error = "The sketch could not be laid on the face.";
        return {};
    }
}

} // namespace bl::kernel
