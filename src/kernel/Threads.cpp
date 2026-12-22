#include "kernel/Threads.h"

#include "kernel/Curves.h"
#include "kernel/Naming.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepTools.hxx>
#include <gp_Cylinder.hxx>
#include <Standard_Failure.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <Geom2d_Curve.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Wire.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace bl::kernel {
namespace {

constexpr double kPi = std::numbers::pi;

std::string fixed(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.2f", v);
    return text;
}

} // namespace

std::optional<ThreadSeat> threadSeat(const TopoDS_Face& face, const TopoDS_Shape& body) {
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() != GeomAbs_Cylinder) {
        return std::nullopt;
    }
    ThreadSeat seat;
    const gp_Cylinder cylinder = surface.Cylinder();
    seat.axes = cylinder.Position();
    seat.radius = cylinder.Radius();
    double u0 = 0, u1 = 0;
    BRepTools::UVBounds(face, u0, u1, seat.from, seat.to);
    // A hole's wall faces the axis, a shaft's faces away from it.
    gp_Pnt middle;
    gp_Vec du, dv;
    surface.D1((u0 + u1) / 2, (seat.from + seat.to) / 2, middle, du, dv);
    gp_Vec normal = du.Crossed(dv);
    if (face.Orientation() == TopAbs_REVERSED) {
        normal.Reverse();
    }
    const gp_Vec axis(seat.axes.Direction()), toMiddle(seat.axes.Location(), middle);
    seat.internal = normal.Dot(toMiddle - axis * toMiddle.Dot(axis)) < 0;
    if (body.IsNull()) {
        return seat;
    }
    // An end is open when the body turns away from the cylinder at every edge there: the end of a shaft or
    // of a through hole, but not a shoulder, the floor of a hole or a round that runs on from the face.
    bool closed[2] = {false, false}, any[2] = {false, false};
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        if (BRep_Tool::Degenerated(edge) || BRep_Tool::IsClosed(edge, face)) {
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        gp_Pnt at;
        gp_Vec way;
        curve.D1(0.5 * (curve.FirstParameter() + curve.LastParameter()), at, way);
        if (std::abs(way.Dot(axis)) > 0.99 * way.Magnitude()) {
            continue; // along the cylinder: the side of a keyway
        }
        const double along = gp_Vec(seat.axes.Location(), at).Dot(axis);
        const int end = along - seat.from < seat.to - along ? 0 : 1;
        any[end] = true;
        bool away = false;
        for (const TopoDS_Face& side : adjacentFaces(body, edge)) {
            if (side.IsSame(face)) {
                continue;
            }
            // Into the other face from the edge, against the way out of the cylinder there.
            for (TopExp_Explorer e(side.Oriented(TopAbs_FORWARD), TopAbs_EDGE); e.More(); e.Next()) {
                if (!e.Current().IsSame(edge)) {
                    continue;
                }
                double first = 0, last = 0;
                const Handle(Geom2d_Curve) rim = BRep_Tool::CurveOnSurface(TopoDS::Edge(e.Current()), side, first, last);
                if (rim.IsNull()) {
                    break;
                }
                const gp_Pnt2d uv = rim->Value(0.5 * (first + last));
                gp_Pnt p;
                gp_Vec su, sv;
                BRepAdaptor_Surface(side).D1(uv.X(), uv.Y(), p, su, sv);
                gp_Vec inwards = su.Crossed(sv).Crossed(e.Current().Orientation() == TopAbs_REVERSED ? -way : way);
                gp_Vec out(seat.axes.Location(), at);
                out -= axis * out.Dot(axis);
                if (seat.internal) {
                    out.Reverse();
                }
                if (inwards.Magnitude() > 1e-12 && out.Magnitude() > 1e-12) {
                    away = inwards.Normalized().Dot(out.Normalized()) < -0.02;
                }
                break;
            }
        }
        closed[end] = closed[end] || !away;
    }
    seat.openFrom = any[0] && !closed[0];
    seat.openTo = any[1] && !closed[1];
    return seat;
}

double threadDepth(const ThreadForm& f) {
    return f.pitch * (1.0 - f.root - f.crest) / 2.0 / std::tan(f.angle * kPi / 360.0);
}

TopoDS_Shape threadGroove(const gp_Ax3& start, double radius, const ThreadCut& t, std::string& error) {
    const ThreadForm& f = t.form;
    const double p = f.pitch;
    if (!(p > 0.0) || !(f.major > 0.0)) {
        error = "The thread needs a diameter and a pitch.";
        return {};
    }
    if (!(f.angle >= 20.0 && f.angle <= 120.0) || f.crest < 0.0 || f.root < 0.0 || f.crest + f.root > 0.8) {
        error = "The thread's form is not one that can be cut.";
        return {};
    }
    if (!(t.length > 0.0)) {
        error = "The thread needs a length.";
        return {};
    }
    if (t.length / p > 2000.0) {
        error = "The thread has too many turns: over 2000.";
        return {};
    }
    const double depth = threadDepth(f);
    if (t.clearance < 0.0 || t.clearance > 0.5 * depth) {
        error = "The clearance must be between 0 and half the thread's depth (" + fixed(0.5 * depth) + " mm).";
        return {};
    }
    const double tanFlank = std::tan(f.angle * kPi / 360.0);
    const double shift = t.internal ? t.clearance : -t.clearance;
    const double major = f.major / 2.0 + shift, minor = f.major / 2.0 - depth + shift;
    if (minor <= 0.05 * f.major) {
        error = "The thread is too deep for its diameter.";
        return {};
    }
    // In the plane through the axis, the groove a thread cuts: in a hole it has the shape of the
    // external thread's tooth (half widths along the axis at the minor and major radius), carried a
    // little further in so no cut meets the bore flush; on a shaft it is the space between two teeth,
    // carried out past the shaft with its sides kept just under a pitch apart.
    const double halfMinor = p * (1.0 - f.root) / 2.0, halfMajor = p * f.crest / 2.0; // the tooth's
    std::vector<std::pair<double, double>> outline; // (radius, half width) from the inside out
    if (t.internal) {
        const double reach = std::min(0.15 * p, 0.9 * (p / 2.0 - halfMinor) / tanFlank);
        const double inner = minor - reach;
        if (radius < inner) {
            error = "The hole is smaller than the thread's minor diameter: make it at least " + fixed(2.0 * inner) + " mm.";
            return {};
        }
        if (radius >= major) {
            error = "The hole is as big as the thread: make it smaller than " + fixed(2.0 * major) + " mm.";
            return {};
        }
        outline = {{inner, halfMinor + reach * tanFlank}, {major, halfMajor}};
    } else {
        if (radius <= minor) {
            error = "The shaft is thinner than the thread's minor diameter (" + fixed(2.0 * minor) + " mm).";
            return {};
        }
        // The flanks run straight on past the major radius (no corner on the shaft's surface, where
        // the cut would meet it edge-on) until they are nearly a pitch apart.
        const double rootHalf = p * f.root / 2.0, widest = 0.49 * p;
        const double flare = minor + (widest - rootHalf) / tanFlank;
        outline = {{minor, rootHalf}, {flare, widest}, {std::max(radius, flare) + 0.5 * p, widest}};
    }
    try {
        const gp_Dir along = start.Direction();
        const gp_Vec axial(along), out(start.XDirection());
        // The groove's centre runs to a pitch past an open end (so the thread runs out of it) and stops
        // half a pitch short of any other.
        const double from = t.openStart ? -p : p / 2.0, to = t.openEnd ? t.length + p : t.length - p / 2.0;
        if (to - from < 0.01 * p) {
            error = "The thread is too short: it needs more than a pitch (" + fixed(p) + " mm).";
            return {};
        }
        const gp_Ax3 place(start.Location().Translated(axial * from), along, start.XDirection());
        HelixSizes h;
        h.radius = f.major / 2.0;
        h.pitch = p;
        h.turns = (to - from) / p;
        h.clockwise = t.leftHand;
        // A turn to an edge: grooves swept along edges that wind round many times are hard for the
        // cuts to tell inside from outside.
        const TopoDS_Wire spine = helix(place, h, error, 1.0);
        if (spine.IsNull()) {
            return {};
        }
        const auto at = [&](double r, double z) { return place.Location().Translated(out * r + axial * z); };
        BRepBuilderAPI_MakePolygon polygon;
        for (const auto& [r, half] : outline) {
            polygon.Add(at(r, -half));
        }
        for (auto it = outline.rbegin(); it != outline.rend(); ++it) {
            if (it->second > 1e-6 || it == outline.rbegin()) {
                polygon.Add(at(it->first, it->second));
            }
        }
        polygon.Close();
        BRepOffsetAPI_MakePipeShell sweep(spine);
        sweep.SetMode(true); // on a helix the Frenet frame screws along with it: the groove keeps its plane through the axis
        sweep.Add(polygon.Wire());
        sweep.Build();
        if (!sweep.IsDone() || !sweep.MakeSolid() || !BRepCheck_Analyzer(sweep.Shape()).IsValid()) {
            error = "The thread could not be built. Check its size and pitch.";
            return {};
        }
        if (t.internal || radius <= major + 1e-6) {
            return sweep.Shape();
        }
        // A shaft wider than the thread is first turned down to it over the thread's length.
        const double sleeveFrom = t.openStart ? -p : 0.0, sleeveTo = t.openEnd ? t.length + p : t.length;
        gp_Ax2 base(start.Location().Translated(axial * sleeveFrom), along, start.XDirection());
        base.Rotate(gp_Ax1(base.Location(), along), 2.0); // its seam off the groove's end face
        const TopoDS_Shape sleeve =
            BRepAlgoAPI_Cut(BRepPrimAPI_MakeCylinder(base, radius + p, sleeveTo - sleeveFrom).Shape(),
                            BRepPrimAPI_MakeCylinder(base, major, sleeveTo - sleeveFrom).Shape())
                .Shape();
        BRepAlgoAPI_Fuse both(sleeve, sweep.Shape());
        if (!both.IsDone() || !BRepCheck_Analyzer(both.Shape()).IsValid()) {
            error = "The thread could not be cut. Check its size and pitch.";
            return {};
        }
        return both.Shape();
    } catch (const Standard_Failure&) {
        error = "The thread could not be built. Check its size and pitch.";
        return {};
    }
}

} // namespace bl::kernel
