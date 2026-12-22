#include "kernel/Analytic.h"

#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <ElSLib.hxx>
#include <GeomAdaptor_Curve.hxx>
#include <GeomAdaptor_SurfaceOfLinearExtrusion.hxx>
#include <GeomAdaptor_SurfaceOfRevolution.hxx>
#include <Geom2d_Curve.hxx>
#include <Geom_ConicalSurface.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_RectangularTrimmedSurface.hxx>
#include <Geom_SphericalSurface.hxx>
#include <Geom_SurfaceOfLinearExtrusion.hxx>
#include <Geom_SurfaceOfRevolution.hxx>
#include <Geom_ToroidalSurface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Iterator.hxx>
#include <gp_Ax2d.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec2d.hxx>

#include <cmath>
#include <numbers>

namespace bl::kernel {
namespace {

// The surface `s` is, if any. Not a plane: turned from a line across the axis it has a middle where the
// parameters end, and nothing is wrong with it as it is.
Handle(Geom_Surface) elementaryOf(const Handle(Geom_Surface)& s) {
    const auto made = [](const Adaptor3d_Surface& a) -> Handle(Geom_Surface) {
        switch (a.GetType()) {
        case GeomAbs_Cylinder: return new Geom_CylindricalSurface(a.Cylinder());
        case GeomAbs_Cone: return new Geom_ConicalSurface(a.Cone());
        case GeomAbs_Sphere: return new Geom_SphericalSurface(a.Sphere());
        case GeomAbs_Torus: return new Geom_ToroidalSurface(a.Torus());
        default: return {};
        }
    };
    const auto adapted = [](const Handle(Geom_Curve)& c) {
        const Handle(GeomAdaptor_Curve) curve = new GeomAdaptor_Curve();
        curve->Load(c, c->FirstParameter(), c->LastParameter());
        return curve;
    };
    if (const auto turned = Handle(Geom_SurfaceOfRevolution)::DownCast(s)) {
        return made(GeomAdaptor_SurfaceOfRevolution(adapted(turned->BasisCurve()), turned->Axis()));
    }
    if (const auto drawn = Handle(Geom_SurfaceOfLinearExtrusion)::DownCast(s)) {
        return made(GeomAdaptor_SurfaceOfLinearExtrusion(adapted(drawn->BasisCurve()), drawn->Direction()));
    }
    return {};
}

gp_Pnt2d parametersOn(const Handle(Geom_Surface)& s, const gp_Pnt& p) {
    double u = 0.0, v = 0.0;
    if (const auto cylinder = Handle(Geom_CylindricalSurface)::DownCast(s)) {
        ElSLib::Parameters(cylinder->Cylinder(), p, u, v);
    } else if (const auto cone = Handle(Geom_ConicalSurface)::DownCast(s)) {
        ElSLib::Parameters(cone->Cone(), p, u, v);
    } else if (const auto sphere = Handle(Geom_SphericalSurface)::DownCast(s)) {
        ElSLib::Parameters(sphere->Sphere(), p, u, v);
    } else if (const auto torus = Handle(Geom_ToroidalSurface)::DownCast(s)) {
        ElSLib::Parameters(torus->Torus(), p, u, v);
    }
    return {u, v};
}

} // namespace

TopoDS_Face analytic(const TopoDS_Face& face) {
    Handle(Geom_Surface) from = BRep_Tool::Surface(face); // where it is
    if (const auto trimmed = Handle(Geom_RectangularTrimmedSurface)::DownCast(from)) {
        from = trimmed->BasisSurface();
    }
    const Handle(Geom_Surface) to = elementaryOf(from);
    if (to.IsNull() || face.NbChildren() == 0) {
        return face;
    }
    double u0 = 0.0, u1 = 0.0, v0 = 0.0, v1 = 0.0;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    if (!(u1 - u0 > 1e-9) || !(v1 - v0 > 1e-9)) {
        return face;
    }

    // Both run evenly, so one goes over into the other by a shift, turned round or not.
    const bool roundV = to->IsVPeriodic();
    const auto wrapped = [](double angle) { return std::remainder(angle, 2.0 * std::numbers::pi); };
    const double um = (u0 + u1) / 2, vm = (v0 + v1) / 2;
    const double du = std::min(0.4, (u1 - u0) / 4), dv = std::min(roundV ? 0.4 : (v1 - v0) / 4, (v1 - v0) / 4);
    const gp_Pnt2d here = parametersOn(to, from->Value(um, vm));
    const double alongU = wrapped(parametersOn(to, from->Value(um + du, vm)).X() - here.X()) / du;
    const double stepV = parametersOn(to, from->Value(um, vm + dv)).Y() - here.Y();
    const double alongV = (roundV ? wrapped(stepV) : stepV) / dv;
    if (std::abs(std::abs(alongU) - 1.0) > 1e-6 || std::abs(std::abs(alongV) - 1.0) > 1e-6) {
        return face;
    }
    const double a = std::copysign(1.0, alongU), b = std::copysign(1.0, alongV);
    const double d = here.Y() - b * vm;
    double c = here.X() - a * um;
    c -= 2.0 * std::numbers::pi * std::round((a * um + c - std::numbers::pi) / (2.0 * std::numbers::pi)); // the turn from 0
    if (!to->IsVPeriodic() && Handle(Geom_SphericalSurface)::DownCast(to) &&
        std::max(std::abs(b * v0 + d), std::abs(b * v1 + d)) > std::numbers::pi / 2 + 1e-9) {
        return face;
    }
    for (int i = 0; i <= 4; ++i) {
        for (int k = 0; k <= 4; ++k) {
            const double u = u0 + (u1 - u0) * i / 4, v = v0 + (v1 - v0) * k / 4;
            if (from->Value(u, v).Distance(to->Value(a * u + c, b * v + d)) > 1e-6) {
                return face;
            }
        }
    }

    const bool over = a * b < 0.0; // the other side of it is up
    const TopoDS_Face old = TopoDS::Face(face.Oriented(TopAbs_FORWARD));
    const BRep_Builder builder;
    TopoDS_Face made;
    builder.MakeFace(made, to, BRep_Tool::Tolerance(face));
    const auto moved = [&](const Handle(Geom2d_Curve)& curve) {
        const Handle(Geom2d_Curve) copy = Handle(Geom2d_Curve)::DownCast(curve->Copy());
        if (a < 0.0) {
            copy->Mirror(gp_Ax2d(gp_Pnt2d(0, 0), gp_Dir2d(0, 1)));
        }
        if (b < 0.0) {
            copy->Mirror(gp_Ax2d(gp_Pnt2d(0, 0), gp_Dir2d(1, 0)));
        }
        copy->Translate(gp_Vec2d(c, d));
        return copy;
    };
    for (TopExp_Explorer it(old, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(it.Current().Oriented(TopAbs_FORWARD));
        double first = 0.0, last = 0.0;
        const Handle(Geom2d_Curve) one = BRep_Tool::CurveOnSurface(edge, old, first, last);
        if (one.IsNull()) {
            return face;
        }
        if (BRep_Tool::IsClosed(edge, old)) {
            const Handle(Geom2d_Curve) two = BRep_Tool::CurveOnSurface(TopoDS::Edge(edge.Reversed()), old, first, last);
            builder.UpdateEdge(edge, moved(over ? two : one), moved(over ? one : two), made, BRep_Tool::Tolerance(edge));
        } else {
            builder.UpdateEdge(edge, moved(one), made, BRep_Tool::Tolerance(edge));
        }
        builder.Range(edge, made, first, last);
    }
    for (TopoDS_Iterator it(old); it.More(); it.Next()) {
        builder.Add(made, over ? it.Value().Reversed() : it.Value());
    }
    const bool reversed = (face.Orientation() == TopAbs_REVERSED) != over;
    made.Orientation(reversed ? TopAbs_REVERSED : TopAbs_FORWARD);
    return made;
}

} // namespace bl::kernel
