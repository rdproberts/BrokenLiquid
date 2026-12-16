#include "kernel/Curves.h"

#include "kernel/Features.h"

#include <BRepAlgoAPI_Section.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepLib.hxx>
#include <BRepProj_Projection.hxx>
#include <BRep_Builder.hxx>
#include <Geom2d_Line.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_ConicalSurface.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <Standard_Failure.hxx>
#include <TColgp_HArray1OfPnt.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>

namespace bl::kernel {
namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kMaxTurns = 1000.0;

// A right-handed frame on `place`, turned about its normal to the start angle.
gp_Ax3 startFrame(const gp_Ax3& place, double startAngle) {
    gp_Ax3 frame(place.Location(), place.Direction(), place.XDirection());
    frame.Rotate(frame.Axis(), startAngle * kPi / 180.0);
    return frame;
}

// Edges joined into wires where their ends meet.
TopoDS_Shape wiresOf(const std::vector<TopoDS_Edge>& edges) {
    Handle(TopTools_HSequenceOfShape) in = new TopTools_HSequenceOfShape;
    for (const TopoDS_Edge& e : edges) {
        in->Append(e);
    }
    Handle(TopTools_HSequenceOfShape) out;
    ShapeAnalysis_FreeBounds::ConnectEdgesToWires(in, 1e-4, false, out);
    if (out.IsNull() || out->Length() == 0) {
        return {};
    }
    if (out->Length() == 1) {
        return out->Value(1);
    }
    TopoDS_Compound all;
    BRep_Builder builder;
    builder.MakeCompound(all);
    for (int i = 1; i <= out->Length(); ++i) {
        builder.Add(all, out->Value(i));
    }
    return all;
}

std::vector<TopoDS_Edge> edgesOf(const TopoDS_Shape& shape) {
    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
        edges.push_back(TopoDS::Edge(it.Current()));
    }
    return edges;
}

TopoDS_Compound compoundOf(const std::vector<TopoDS_Face>& faces) {
    TopoDS_Compound all;
    BRep_Builder builder;
    builder.MakeCompound(all);
    for (const TopoDS_Face& f : faces) {
        builder.Add(all, f);
    }
    return all;
}

} // namespace

std::string helixSizeError(const HelixSizes& s, bool spiral) {
    if (!(s.radius > 1e-6 && s.radius <= kModelLimit)) {
        return "Give the circle a radius above zero.";
    }
    if (!(s.turns > 1e-6 && s.turns <= kMaxTurns)) {
        return "Give it from a fraction of a turn up to 1000 turns.";
    }
    if (!std::isfinite(s.startAngle) || std::abs(s.startAngle) > 1e5) {
        return "Check the start angle.";
    }
    if (spiral) {
        if (!(std::abs(s.pitch) > 1e-6) || !std::isfinite(s.pitch)) {
            return "Give the spiral a pitch: how much further out each turn is.";
        }
        const double end = s.radius + s.pitch * s.turns;
        if (!(end > 1e-3) || end > kModelLimit) {
            return "The spiral would reach its centre. Use fewer turns or a smaller pitch.";
        }
        return {};
    }
    if (!(s.pitch > 1e-6) || s.pitch * s.turns > kModelLimit) {
        return "Give the helix a pitch above zero and keep it within 1 km.";
    }
    if (!(std::abs(s.taper) < 89.0)) {
        return "Keep the taper under 89 degrees.";
    }
    const double end = s.radius + s.pitch * s.turns * std::tan(s.taper * kPi / 180.0);
    if (!(end > 1e-3)) {
        return "The taper would close the helix to a point. Reduce the taper or the height.";
    }
    return {};
}

TopoDS_Wire helix(const gp_Ax3& place, const HelixSizes& s, std::string& error, double turnsPerEdge) {
    error = helixSizeError(s, false);
    if (!error.empty()) {
        return {};
    }
    try {
        const gp_Ax3 frame = startFrame(place, s.startAngle);
        // Unrolled, the helix is a straight line on its cylinder or cone: one turn runs 2 pi round
        // (backwards when clockwise) and rises a pitch, which on a cone is pitch / cos(taper) along it.
        const double taper = s.taper * kPi / 180.0;
        Handle(Geom_Surface) surface;
        double along = s.pitch;
        if (std::abs(s.taper) < 1e-9) {
            surface = new Geom_CylindricalSurface(frame, s.radius);
        } else {
            surface = new Geom_ConicalSurface(frame, taper, s.radius);
            along = s.pitch / std::cos(taper);
        }
        const double run = (s.clockwise ? -2.0 : 2.0) * kPi;
        Handle(Geom2d_Line) line = new Geom2d_Line(gp_Pnt2d(0, 0), gp_Dir2d(run, along));
        // A few turns to an edge: long edges that wind round many times are hard to approximate.
        const int pieces = std::max(1, static_cast<int>(std::ceil(s.turns / turnsPerEdge - 1e-9)));
        const double step = s.turns * std::hypot(run, along) / pieces;
        BRepBuilderAPI_MakeWire wire;
        for (int i = 0; i < pieces; ++i) {
            const TopoDS_Edge edge = BRepBuilderAPI_MakeEdge(line, surface, i * step, (i + 1) * step);
            if (!BRepLib::BuildCurve3d(edge, 1e-7, GeomAbs_C1, 14, 110)) {
                error = "The helix could not be built. Try fewer turns.";
                return {};
            }
            wire.Add(edge);
            if (!wire.IsDone()) {
                error = "The helix could not be built. Try fewer turns.";
                return {};
            }
        }
        return wire.Wire();
    } catch (const Standard_Failure&) {
        error = "The helix could not be built. Check its sizes.";
        return {};
    }
}

TopoDS_Wire spiral(const gp_Ax3& place, const HelixSizes& s, std::string& error) {
    error = helixSizeError(s, true);
    if (!error.empty()) {
        return {};
    }
    try {
        const gp_Ax3 frame = startFrame(place, s.startAngle);
        const gp_Vec x(frame.XDirection()), y(frame.YDirection());
        const double sense = s.clockwise ? -1.0 : 1.0, grow = s.pitch / (2.0 * kPi);
        const double sweep = 2.0 * kPi * s.turns;
        const auto at = [&](double t) {
            const double r = s.radius + grow * t;
            return frame.Location().Translated(x * (r * std::cos(sense * t)) + y * (r * std::sin(sense * t)));
        };
        // 48 points a turn joined by a smooth curve through them: within a thousandth of a millimetre
        // of the spiral on all but tiny ones.
        const int count = std::clamp(static_cast<int>(std::ceil(48.0 * s.turns)), 16, 48000) + 1;
        Handle(TColgp_HArray1OfPnt) points = new TColgp_HArray1OfPnt(1, count);
        for (int i = 0; i < count; ++i) {
            points->SetValue(i + 1, at(sweep * i / (count - 1)));
        }
        GeomAPI_Interpolate fit(points, false, 1e-9);
        fit.Perform();
        if (!fit.IsDone()) {
            error = "The spiral could not be built. Check its sizes.";
            return {};
        }
        return BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(fit.Curve()).Edge()).Wire();
    } catch (const Standard_Failure&) {
        error = "The spiral could not be built. Check its sizes.";
        return {};
    }
}

TopoDS_Shape projectOnto(const std::vector<TopoDS_Edge>& curves, const std::vector<TopoDS_Face>& faces,
                         const gp_Dir& along, std::string& error) {
    if (curves.empty()) {
        error = "The sketch has no curves to project.";
        return {};
    }
    if (faces.empty()) {
        error = "Pick the faces to project onto.";
        return {};
    }
    try {
        const TopoDS_Shape wires = wiresOf(curves);
        const TopoDS_Compound target = compoundOf(faces);
        std::vector<TopoDS_Edge> landed;
        for (TopExp_Explorer it(wires, TopAbs_WIRE); it.More(); it.Next()) {
            BRepProj_Projection projection(it.Current(), target, along);
            if (projection.IsDone()) {
                const std::vector<TopoDS_Edge> edges = edgesOf(projection.Shape());
                landed.insert(landed.end(), edges.begin(), edges.end());
            }
        }
        if (landed.empty()) {
            error = "The curves miss the faces. Pick faces that lie across the sketch.";
            return {};
        }
        return wiresOf(landed);
    } catch (const Standard_Failure&) {
        error = "The curves could not be projected onto these faces.";
        return {};
    }
}

TopoDS_Shape intersection(const std::vector<TopoDS_Face>& faces, const std::optional<gp_Pln>& plane,
                          const std::vector<TopoDS_Face>& others, std::string& error) {
    if (faces.empty() || (!plane && others.empty())) {
        error = plane ? "Pick the faces to cut with the plane." : "Pick faces on both sides, or a plane.";
        return {};
    }
    try {
        const TopoDS_Compound a = compoundOf(faces);
        std::unique_ptr<BRepAlgoAPI_Section> section =
            plane ? std::make_unique<BRepAlgoAPI_Section>(a, *plane, false)
                  : std::make_unique<BRepAlgoAPI_Section>(a, compoundOf(others), false);
        section->Approximation(true);
        section->Build();
        if (!section->IsDone()) {
            error = "Where these faces meet could not be worked out.";
            return {};
        }
        const std::vector<TopoDS_Edge> edges = edgesOf(section->Shape());
        if (edges.empty()) {
            error = plane ? "The plane misses the faces." : "The faces do not meet.";
            return {};
        }
        return wiresOf(edges);
    } catch (const Standard_Failure&) {
        error = "Where these faces meet could not be worked out.";
        return {};
    }
}

TopoDS_Wire onlyWire(const TopoDS_Shape& curves) {
    if (curves.IsNull()) {
        return {};
    }
    if (curves.ShapeType() == TopAbs_WIRE) {
        return TopoDS::Wire(curves);
    }
    TopoDS_Wire found;
    for (TopExp_Explorer it(curves, TopAbs_WIRE); it.More(); it.Next()) {
        if (!found.IsNull()) {
            return {};
        }
        found = TopoDS::Wire(it.Current());
    }
    return found;
}

} // namespace bl::kernel
