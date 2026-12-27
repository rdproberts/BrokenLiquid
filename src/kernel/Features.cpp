#include "kernel/Features.h"
#include "kernel/Rails.h"

#include "kernel/Inside.h"
#include "kernel/Overlap.h"
#include "kernel/RoundMaker.h"
#include "kernel/Setback.h"

#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"
#include "sketch/Spline.h"

#include <BRep_TEdge.hxx>
#include <BRep_TVertex.hxx>
#include <Geom2d_Curve.hxx>
#include <Precision.hxx>
#include <gp_Cone.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Vec2d.hxx>
#include <BRepAlgoAPI_Check.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <Geom_Ellipse.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Domain.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_Vinert.hxx>
#include <GProp_GProps.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepOffsetAPI_DraftAngle.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <Message_ProgressIndicator.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <ShapeBuild_ReShape.hxx>
#include <ShapeUpgrade_ShapeDivideClosed.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <BRepTools_History.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <Standard_Failure.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <ElSLib.hxx>
#include <ElCLib.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Curve2d.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_Circle.hxx>
#include <Geom_Surface.hxx>
#include <ShapeFix_Face.hxx>
#include <NCollection_Array1.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <NCollection_DataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_List.hxx>
#include <NCollection_Map.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <map>
#include <set>
#include <string_view>
#include <type_traits>
#include <chrono>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>

namespace bl::kernel {
namespace {

using sketch::Curve;
using sketch::CurveType;
using sketch::Loop;
using sketch::P2;
using sketch::Piece;
using sketch::Region;

constexpr double kVertexTolerance = 1e-6;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

void fail(std::string* error, const std::string& text) {
    if (error) {
        *error = text;
    }
}

// What the rebuild shows after "The <feature> failed: " when the modelling library gave no reason,
// or threw `e`.
constexpr const char* kNoReason = "the modelling library could not build it";
std::string thrown(const Standard_Failure& e) {
    const std::string what = e.what() ? e.what() : "";
    return what.empty() ? kNoReason : std::string(kNoReason) + " (" + what + ")";
}

std::atomic<StopCheck> g_stopCheck{nullptr};
constexpr const char* kStopped = "it was stopped (Esc)";

// The start of the operation running on this thread when it is made of many steps (OneOperation):
// the stop check counts from there. Each step on its own may be too short to be stopped.
thread_local std::optional<std::chrono::steady_clock::time_point> t_operationStart;
thread_local std::optional<std::chrono::steady_clock::time_point> t_limitEnd; // of a TimeLimit

class OneOperation {
public:
    OneOperation() : m_outer(!t_operationStart) {
        if (m_outer) {
            t_operationStart = std::chrono::steady_clock::now();
        }
    }
    ~OneOperation() {
        if (m_outer) {
            t_operationStart.reset();
        }
    }
    OneOperation(const OneOperation&) = delete;
    OneOperation& operator=(const OneOperation&) = delete;

private:
    bool m_outer;
};

// Watches a long modelling operation, which asks it now and then whether to stop (OCCT's helper
// threads too): when the check set by setStopCheck says so, after `limit` seconds when one is
// given (0: none), or at the end of a TimeLimit.
class Watch : public Message_ProgressIndicator {
public:
    explicit Watch(double limit = 0.0)
        : m_start(std::chrono::steady_clock::now()), m_operationStart(t_operationStart.value_or(m_start)), m_end(t_limitEnd), m_limit(limit) {}
    bool UserBreak() override {
        const auto now = std::chrono::steady_clock::now();
        if ((m_end && now > *m_end) || (m_limit > 0.0 && std::chrono::duration<double>(now - m_start).count() > m_limit)) {
            m_ranOut = true;
            return true;
        }
        const double seconds = std::chrono::duration<double>(now - m_operationStart).count();
        if (const StopCheck check = g_stopCheck.load(); check && check(seconds)) {
            m_stopped = true;
            return true;
        }
        return false;
    }
    void Show(const Message_ProgressScope&, const bool) override {}
    bool stopped() const { return m_stopped; }
    bool ranOut() const { return m_ranOut; }

private:
    std::chrono::steady_clock::time_point m_start;
    std::chrono::steady_clock::time_point m_operationStart;
    std::optional<std::chrono::steady_clock::time_point> m_end;
    double m_limit;
    std::atomic<bool> m_stopped{false};
    std::atomic<bool> m_ranOut{false};
};

class PlaneMap {
public:
    explicit PlaneMap(const gp_Ax3& plane) : m_plane(plane) {}
    gp_Pnt at(P2 p) const {
        return m_plane.Location()
            .Translated(gp_Vec(m_plane.XDirection()) * p.x)
            .Translated(gp_Vec(m_plane.YDirection()) * p.y);
    }
    gp_Dir normal() const { return m_plane.Direction(); }
    gp_Dir xDir() const { return m_plane.XDirection(); }

private:
    gp_Ax3 m_plane;
};

// A sketch spline (or a part of one, from sketch::segment) as a curve in the sketch plane, with the
// same knots and poles so it runs exactly where the sketch draws it.
Handle(Geom_BSplineCurve) curveOf(const sketch::BSpline& b, const PlaneMap& map) {
    NCollection_Array1<gp_Pnt> poles(1, static_cast<int>(b.poles.size()));
    for (size_t i = 0; i < b.poles.size(); ++i) {
        poles.SetValue(static_cast<int>(i) + 1, map.at(b.poles[i]));
    }
    std::vector<double> knots;
    std::vector<int> mults;
    for (double k : b.knots) {
        if (!knots.empty() && k == knots.back()) {
            ++mults.back();
        } else {
            knots.push_back(k);
            mults.push_back(1);
        }
    }
    NCollection_Array1<double> k(1, static_cast<int>(knots.size()));
    NCollection_Array1<int> m(1, static_cast<int>(knots.size()));
    for (size_t i = 0; i < knots.size(); ++i) {
        k.SetValue(static_cast<int>(i) + 1, knots[i]);
        m.SetValue(static_cast<int>(i) + 1, mults[i]);
    }
    if (b.weights.size() == b.poles.size()) {
        NCollection_Array1<double> w(1, static_cast<int>(b.weights.size()));
        for (size_t i = 0; i < b.weights.size(); ++i) {
            w.SetValue(static_cast<int>(i) + 1, b.weights[i]);
        }
        return new Geom_BSplineCurve(poles, w, k, m, b.degree, false);
    }
    return new Geom_BSplineCurve(poles, k, m, b.degree, false);
}

// An ellipse as the exact curve, counter-clockwise or the other way about the plane's normal. As a spline it
// has breaks in its speed, and the library offsets and thickens no wall that is made on one.
Handle(Geom_Ellipse) ellipseOf(const sketch::Sketch& s, const Curve& c, const PlaneMap& map, bool ccw) {
    const P2 centre = sketch::centerOf(s, c);
    const sketch::Point *p = c.points.size() == 2 ? s.point(c.points[0]) : nullptr, *q = p ? s.point(c.points[1]) : nullptr;
    if (!q) {
        return {};
    }
    P2 a = P2{p->x, p->y} - centre, b = P2{q->x, q->y} - centre;
    if (sketch::length(b) > sketch::length(a)) {
        std::swap(a, b);
    }
    if (sketch::length(b) < 1e-7) {
        return {};
    }
    const gp_Pnt at = map.at(centre);
    const gp_Ax2 axes(at, ccw ? map.normal() : map.normal().Reversed(), gp_Dir(gp_Vec(at, map.at(centre + a))));
    return new Geom_Ellipse(axes, sketch::length(a), sketch::length(b));
}

// The edge round an ellipse from one vertex to another, or all the way.
TopoDS_Edge ellipseEdge(const Handle(Geom_Ellipse)& ellipse, const TopoDS_Vertex& a, const TopoDS_Vertex& b) {
    const double from = ElCLib::Parameter(ellipse->Elips(), BRep_Tool::Pnt(a));
    double to = ElCLib::Parameter(ellipse->Elips(), BRep_Tool::Pnt(b));
    if (a.IsSame(b)) {
        to = from + kTwoPi;
    } else if (to <= from + 1e-12) {
        to += kTwoPi;
    }
    BRepBuilderAPI_MakeEdge make(ellipse, a, b, from, to);
    return make.IsDone() ? make.Edge() : TopoDS_Edge();
}

// How sharply a spline bends just before a joint of its pieces (`side` -1) or just after it (1); 0: it is straight.
double bendBeside(const sketch::BSpline& b, double u, double span, double side) {
    const double t = u + side * 1e-6 * span;
    const P2 d = b.derivative(t), dd = b.derivative(t, 2);
    const double speed = sketch::length(d);
    const double bend = speed > 1e-12 ? sketch::cross(d, dd) / (speed * speed * speed) : 0.0;
    return std::abs(bend) * speed * span < 1e-6 ? 0.0 : bend; // turns by next to nothing over the piece
}

// A spline cut at its corners, as the outlines of letters have, and where it starts to bend much more sharply:
// some fonts have small rounds instead of corners. Booleans go wrong on a wall that is bent within one face, or
// that has such a round in it, which they step over as they follow a cut along the wall.
std::vector<sketch::BSpline> betweenCorners(const sketch::BSpline& b, bool cornersOnly) {
    std::vector<double> at{b.first()};
    const double span = b.last() - b.first();
    for (size_t i = 0; i < b.knots.size();) {
        size_t next = i;
        while (next < b.knots.size() && b.knots[next] == b.knots[i]) {
            ++next;
        }
        const double u = b.knots[i];
        if (static_cast<int>(next - i) >= b.degree && u > b.first() + 1e-9 * span && u < b.last() - 1e-9 * span) {
            const double h = 1e-5 * (std::min(u - at.back(), next < b.knots.size() ? b.knots[next] - u : u - at.back()));
            const P2 in = b.at(u) - b.at(u - h), out = b.at(u + h) - b.at(u);
            const double before = bendBeside(b, u, u - b.knots[i - 1], -1.0);
            const double after = next < b.knots.size() ? bendBeside(b, u, b.knots[next] - u, 1.0) : before;
            const double least = std::min(std::abs(before), std::abs(after)), most = std::max(std::abs(before), std::abs(after));
            if (sketch::dot(sketch::normalized(in), sketch::normalized(out)) < 1.0 - 1e-5 || // 0.25 degrees
                (!cornersOnly && most > 5.0 * least)) {
                at.push_back(u);
            }
        }
        i = next;
    }
    at.push_back(b.last());
    if (at.size() == 2) {
        return {b};
    }
    std::vector<sketch::BSpline> out;
    for (size_t i = 0; i + 1 < at.size(); ++i) {
        out.push_back(sketch::segment(b, at[i], at[i + 1]));
    }
    return out;
}

// Whether a spline runs straight from its start to its end.
bool isStraight(const sketch::BSpline& b) {
    const P2 a = b.poles.front(), d = b.poles.back() - a;
    const double len = sketch::length(d);
    if (len < 1e-9) {
        return false;
    }
    double along = 0.0;
    return std::all_of(b.poles.begin(), b.poles.end(), [&](P2 p) {
        const double t = sketch::dot(p - a, d) / len;
        const bool on = std::abs(sketch::cross(p - a, d)) / len < 1e-9 * std::max(1.0, len) && t >= along - 1e-9;
        along = std::max(along, t);
        return on && t <= len + 1e-9;
    });
}

// One closed wire for a loop; consecutive edges share their vertices so the wire keeps them as made.
TopoDS_Wire wireOf(const sketch::Sketch& s, const Loop& loop, const PlaneMap& map,
                   std::vector<std::pair<TopoDS_Edge, sketch::Id>>& edges, std::string* error) {
    const size_t n = loop.pieces.size();
    if (n == 0) {
        fail(error, "empty contour");
        return {};
    }
    BRep_Builder builder;
    std::vector<TopoDS_Vertex> vertices(n);
    for (size_t i = 0; i < n; ++i) {
        builder.MakeVertex(vertices[i], map.at(loop.pieces[i].start), kVertexTolerance);
    }
    BRepBuilderAPI_MakeWire wire;
    for (size_t i = 0; i < n; ++i) {
        const Piece& piece = loop.pieces[i];
        const Curve* c = s.curve(piece.curve);
        if (!c) {
            fail(error, "contour refers to a missing curve");
            return {};
        }
        const TopoDS_Vertex& a = vertices[i];
        const TopoDS_Vertex& b = vertices[(i + 1) % n];
        TopoDS_Edge edge;
        if (c->type == CurveType::Line) {
            BRepBuilderAPI_MakeEdge make(a, b);
            if (!make.IsDone()) {
                fail(error, "could not make an edge for " + s.name(c->id));
                return {};
            }
            edge = make.Edge();
        } else if (c->type == CurveType::Ellipse && !ellipseOf(s, *c, map, true).IsNull()) {
            edge = ellipseEdge(ellipseOf(s, *c, map, piece.t1 > piece.t0), a, b);
            if (edge.IsNull()) {
                fail(error, "could not make an edge for " + s.name(c->id));
                return {};
            }
        } else if (isFreeform(*c)) {
            // The piece as a curve of its own from its lower parameter to its higher one, its end
            // poles put exactly on the contour's vertices; walked the other way, the edge is reversed.
            const bool reversed = piece.t1 < piece.t0;
            sketch::BSpline part = sketch::segment(*sketch::splineOf(s, *c), std::min(piece.t0, piece.t1), std::max(piece.t0, piece.t1));
            const P2 next = loop.pieces[(i + 1) % n].start;
            part.poles.front() = reversed ? next : piece.start;
            part.poles.back() = reversed ? piece.start : next;
            const std::vector<sketch::BSpline> stretches = betweenCorners(part, c->cornersOnly);
            std::vector<TopoDS_Vertex> joints{reversed ? b : a}; // along the spline
            for (size_t j = 1; j < stretches.size(); ++j) {
                builder.MakeVertex(joints.emplace_back(), map.at(stretches[j].poles.front()), kVertexTolerance);
            }
            joints.push_back(reversed ? a : b);
            std::vector<TopoDS_Edge> made;
            for (size_t j = 0; j < stretches.size(); ++j) {
                const sketch::BSpline& one = stretches[j];
                BRepBuilderAPI_MakeEdge make = stretches.size() > 1 && isStraight(one)
                                                   ? BRepBuilderAPI_MakeEdge(joints[j], joints[j + 1])
                                                   : BRepBuilderAPI_MakeEdge(curveOf(one, map), joints[j], joints[j + 1], one.first(), one.last());
                if (!make.IsDone()) {
                    fail(error, "could not make an edge for " + s.name(c->id));
                    return {};
                }
                made.push_back(make.Edge());
                if (reversed) {
                    made.back().Reverse();
                }
            }
            if (reversed) {
                std::reverse(made.begin(), made.end());
            }
            for (size_t j = 0; j + 1 < made.size(); ++j) { // the last one below, as for the other curves
                edges.emplace_back(made[j], c->id);
                wire.Add(made[j]);
                if (!wire.IsDone()) {
                    fail(error, "contour edges do not join near " + s.name(c->id));
                    return {};
                }
            }
            edge = made.back();
        } else {
            const bool ccw = piece.t1 > piece.t0;
            const gp_Pnt center = map.at(sketch::centerOf(s, *c));
            const double r = sketch::radiusOf(s, *c);
            const gp_Ax2 axis(center, ccw ? map.normal() : map.normal().Reversed(), map.xDir());
            const Handle(Geom_Circle) circle = new Geom_Circle(axis, r);
            const gp_Circ g = circle->Circ();
            const double u1 = ElCLib::Parameter(g, BRep_Tool::Pnt(a));
            double u2 = ElCLib::Parameter(g, BRep_Tool::Pnt(b));
            const double sweep = std::abs(piece.t1 - piece.t0);
            if (n == 1 || sweep > kTwoPi - 1e-9) {
                u2 = u1 + kTwoPi;
            } else {
                while (u2 <= u1 + 1e-12) {
                    u2 += kTwoPi;
                }
            }
            BRepBuilderAPI_MakeEdge make(circle, a, b, u1, u2);
            if (!make.IsDone()) {
                fail(error, "could not make an edge for " + s.name(c->id));
                return {};
            }
            edge = make.Edge();
        }
        edges.emplace_back(edge, c->id);
        wire.Add(edge);
        if (!wire.IsDone()) {
            fail(error, "contour edges do not join near " + s.name(c->id));
            return {};
        }
    }
    return wire.Wire();
}

// Whether any two loops of the region come near each other: holes whose boxes overlap, or a hole
// whose box reaches a segment of the outline (boxes in sketch coordinates, swept in x). The loops
// are polygons through points on their curves, arcs sampled at most 0.05 rad apart
// (sketch/Operations.cpp), so a curve strays from its polygon by less than 5e-4 of its radius:
// every box grows by that, and by the distance at which the sketch merges points.
bool loopsComeClose(const sketch::Sketch& s, const Region& region) {
    const std::vector<P2>& outline = region.outer.polygon;
    if (outline.size() < 2) {
        return true;
    }
    double x0 = outline.front().x, y0 = outline.front().y, x1 = x0, y1 = y0;
    for (const P2& p : outline) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
    double pad = 1e-5 * std::hypot(x1 - x0, y1 - y0);
    auto padArcs = [&](const Loop& loop) {
        for (const Piece& piece : loop.pieces) {
            const Curve* c = s.curve(piece.curve);
            if (c && sketch::isRound(*c)) {
                pad = std::max(pad, 5e-4 * sketch::radiusOf(s, *c) + 1e-5 * std::hypot(x1 - x0, y1 - y0));
            } else if (c && isFreeform(*c)) {
                // Splines are sampled at even steps of their parameter: measure how far the curve
                // strays from the polygon between samples, and allow twice that.
                const auto b = sketch::splineOf(s, *c);
                const int steps = std::max(2, static_cast<int>(std::ceil(std::abs(piece.t1 - piece.t0) / b->polygonStep())));
                double stray = 0.0;
                for (int k = 0; k < steps; ++k) {
                    const double ta = piece.t0 + (piece.t1 - piece.t0) * k / steps;
                    const double tb = piece.t0 + (piece.t1 - piece.t0) * (k + 1) / steps;
                    const P2 mid = (b->at(ta) + b->at(tb)) * 0.5;
                    stray = std::max(stray, sketch::length(b->at(0.5 * (ta + tb)) - mid));
                }
                pad = std::max(pad, 2.0 * stray + 1e-5 * std::hypot(x1 - x0, y1 - y0));
            }
        }
    };
    padArcs(region.outer);
    for (const Loop& hole : region.holes) {
        padArcs(hole);
    }

    struct Box {
        double x0, y0, x1, y1;
        bool hole;
    };
    std::vector<Box> boxes;
    for (size_t i = 0; i < outline.size(); ++i) {
        const P2 a = outline[i], b = outline[(i + 1) % outline.size()];
        boxes.push_back({std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad, std::max(a.x, b.x) + pad,
                         std::max(a.y, b.y) + pad, false});
    }
    for (const Loop& hole : region.holes) {
        if (hole.polygon.empty()) {
            return true;
        }
        Box b{1e300, 1e300, -1e300, -1e300, true};
        for (const P2& p : hole.polygon) {
            b = {std::min(b.x0, p.x), std::min(b.y0, p.y), std::max(b.x1, p.x), std::max(b.y1, p.y), true};
        }
        boxes.push_back({b.x0 - pad, b.y0 - pad, b.x1 + pad, b.y1 + pad, true});
    }
    std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.x0 < b.x0; });
    std::vector<const Box*> open; // boxes the sweep is still inside of in x
    for (const Box& b : boxes) {
        std::erase_if(open, [&](const Box* o) { return o->x1 < b.x0; });
        for (const Box* o : open) {
            if ((o->hole || b.hole) && o->y0 <= b.y1 && b.y0 <= o->y1) {
                return true;
            }
        }
        open.push_back(&b);
    }
    return false;
}

// Checking a face is quadratic in its wires (each is classified against every other). When the
// loops keep apart, each wire is checked on a face of its own instead: the outline as it is, a
// hole turned round to bound what it cuts out. That still finds a wire crossing itself or running
// the wrong way round (a lone clockwise wire is an infinite face, which the check refuses).
bool validFace(const TopoDS_Face& face, const TopoDS_Wire& outer, bool wireByWire) {
    if (!wireByWire) {
        return isValid(face);
    }
    TopLoc_Location location;
    const Handle(Geom_Surface) surface = BRep_Tool::Surface(face, location);
    const BRep_Builder builder;
    for (TopoDS_Iterator it(face); it.More(); it.Next()) {
        TopoDS_Face one;
        builder.MakeFace(one, surface, location, BRep_Tool::Tolerance(face));
        builder.Add(one, it.Value().IsSame(outer) ? it.Value() : it.Value().Reversed());
        if (!isValid(one)) {
            return false;
        }
    }
    return true;
}

gp_Pnt edgeMiddle(const TopoDS_Edge& e) {
    const BRepAdaptor_Curve c(e);
    return c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
}

// The face's own edges with their sketch curves: edges kept as made match exactly, edges a fix
// replaced are matched by position.
void mapFaceEdges(const TopoDS_Face& face, const std::vector<std::pair<TopoDS_Edge, sketch::Id>>& made,
                  std::vector<std::pair<TopoDS_Edge, sketch::Id>>& out) {
    NCollection_DataMap<TopoDS_Shape, sketch::Id, TopTools_ShapeMapHasher> exact;
    for (const auto& [m, id] : made) {
        if (!exact.IsBound(m)) {
            exact.Bind(m, id);
        }
    }
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> listed;
    for (const auto& x : out) {
        listed.Add(x.first);
    }
    std::vector<gp_Pnt> middles; // of `made`, worked out the first time an edge was replaced
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge e = TopoDS::Edge(it.Current());
        sketch::Id curve = 0;
        if (const sketch::Id* id = exact.Seek(e)) {
            curve = *id;
        } else {
            if (middles.empty()) {
                for (const auto& entry : made) {
                    middles.push_back(edgeMiddle(entry.first));
                }
            }
            const gp_Pnt middle = edgeMiddle(e);
            double best = std::numeric_limits<double>::infinity();
            for (size_t i = 0; i < made.size(); ++i) {
                const double d = middles[i].Distance(middle);
                if (d < best && d < 1e-4) {
                    best = d;
                    curve = made[i].second;
                }
            }
        }
        if (curve != 0 && listed.Add(e)) {
            out.emplace_back(e, curve);
        }
    }
}

// Solids that do not overlap as one shape.
NamedShape together(std::vector<NamedShape> parts) {
    if (parts.size() == 1) {
        return std::move(parts.front());
    }
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    NamedShape out;
    for (NamedShape& part : parts) {
        builder.Add(all, part.shape);
        out.faces.insert(out.faces.end(), std::make_move_iterator(part.faces.begin()), std::make_move_iterator(part.faces.end()));
    }
    out.shape = all;
    return out;
}

TopoDS_Shape singleSolidOrSelf(const TopoDS_Shape& shape) {
    TopoDS_Shape solid;
    int count = 0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        solid = it.Current();
        ++count;
    }
    return count == 1 ? solid : shape;
}

} // namespace

std::vector<int> defaultRegions(const sketch::Contours& contours) {
    const auto& regions = contours.regions;
    struct Hole {
        size_t of;
        double area;
        std::array<double, 4> box; // x0, y0, x1, y1: a point outside it is outside the hole
        const std::vector<P2>* polygon;
    };
    std::vector<Hole> holes;
    for (size_t j = 0; j < regions.size(); ++j) {
        for (const Loop& hole : regions[j].holes) {
            std::array<double, 4> b{1e300, 1e300, -1e300, -1e300};
            for (const P2& q : hole.polygon) {
                b = {std::min(b[0], q.x), std::min(b[1], q.y), std::max(b[2], q.x), std::max(b[3], q.y)};
            }
            holes.push_back({j, std::abs(hole.area), b, &hole.polygon});
        }
    }
    // The region each one is an island of: that of the smallest hole round it.
    constexpr size_t kNone = std::numeric_limits<size_t>::max();
    std::vector<size_t> around(regions.size(), kNone);
    std::vector<bool> usable(regions.size(), false);
    for (size_t i = 0; i < regions.size(); ++i) {
        const std::optional<P2> p = sketch::interiorPoint(regions[i]);
        usable[i] = p.has_value();
        double least = std::numeric_limits<double>::infinity();
        for (const Hole& h : holes) {
            if (p && h.of != i && h.area < least && p->x >= h.box[0] && p->x <= h.box[2] && p->y >= h.box[1] && p->y <= h.box[3] &&
                sketch::pointInPolygon(*p, *h.polygon)) {
                least = h.area;
                around[i] = h.of;
            }
        }
    }
    std::vector<int> out;
    for (size_t i = 0; i < regions.size(); ++i) {
        // How many outlines it is inside. A gap between some is inside no more than what is round it, and
        // letters that overlap are one: only the way in or out of their strokes counts.
        int level = 0;
        size_t steps = 0;
        for (size_t at = i; at != kNone && steps <= regions.size(); at = around[at], ++steps) {
            const sketch::Region& r = regions[at];
            const bool outer = around[at] != kNone && regions[around[at]].inLetters;
            level += (r.ofLetters ? r.inLetters != outer : !r.gap) ? 1 : 0;
        }
        if (usable[i] && level % 2 == 1) {
            out.push_back(static_cast<int>(i));
        }
    }
    return out;
}

Profile buildProfile(const sketch::Sketch& s, const gp_Ax3& plane, const sketch::Contours& contours,
                     const std::vector<int>& regions, std::string* error) {
    Profile profile;
    if (contours.regions.empty()) {
        fail(error, "the sketch has no closed contour");
        return profile;
    }
    const PlaneMap map(plane);
    for (const Region& region : sketch::joinedRegions(s, contours, regions)) {
        std::vector<std::pair<TopoDS_Edge, sketch::Id>> made;
        const TopoDS_Wire outer = wireOf(s, region.outer, map, made, error);
        if (outer.IsNull()) {
            return {};
        }
        BRepBuilderAPI_MakeFace maker(gp_Pln(plane), outer, true);
        for (const Loop& hole : region.holes) {
            const TopoDS_Wire w = wireOf(s, hole, map, made, error);
            if (w.IsNull()) {
                return {};
            }
            maker.Add(w);
        }
        if (!maker.IsDone()) {
            fail(error, "could not make a face from the contour");
            return {};
        }
        TopoDS_Face face = maker.Face();
        constexpr size_t kManyHoles = 32; // below this, checking the whole face is quick
        if (!validFace(face, outer, region.holes.size() >= kManyHoles && !loopsComeClose(s, region))) {
            ShapeFix_Face fix(face);
            fix.Perform();
            face = fix.Face();
            if (!isValid(face)) {
                fail(error, "the contour does not make a valid face (does it cross itself?)");
                return {};
            }
        }
        profile.faces.push_back(face);
        mapFaceEdges(face, made, profile.edges);
    }
    if (profile.faces.empty()) {
        fail(error, "no region selected");
    }
    return profile;
}

NamedShape extrude(const Profile& profile, const gp_Dir& direction, double length, const std::string& feature,
                   const std::string& sketchKey, std::string* error) {
    if (profile.empty()) {
        fail(error, "nothing to extrude");
        return {};
    }
    if (std::abs(length) < 1e-7) {
        fail(error, "the depth is zero");
        return {};
    }
    if (!(std::abs(length) <= kModelLimit)) {
        fail(error, "the depth is longer than the largest model (1 km)");
        return {};
    }
    std::vector<NamedShape> parts;
    for (const TopoDS_Face& face : profile.faces) {
        BRepPrimAPI_MakePrism prism(face, gp_Vec(direction) * length, true);
        prism.Build();
        if (!prism.IsDone()) {
            fail(error, kNoReason);
            return {};
        }
        NamedShape part;
        part.shape = prism.Shape();
        for (const auto& [edge, curve] : profile.edges) {
            const auto& generated = prism.Generated(edge);
            for (auto it = generated.cbegin(); it != generated.cend(); ++it) {
                if (it->ShapeType() == TopAbs_FACE) {
                    part.add(TopoDS::Face(*it), feature + "/Side(" + sketchKey + ":" + std::to_string(curve) + ")");
                }
            }
        }
        part.add(TopoDS::Face(prism.FirstShape()), feature + "/StartCap");
        part.add(TopoDS::Face(prism.LastShape()), feature + "/EndCap");
        orientAsInShape(part);
        parts.push_back(std::move(part));
    }
    return together(std::move(parts)); // the profile's faces share no boundary, so neither do these
}

NamedShape revolve(const Profile& profile, const gp_Ax1& axis, double angle, const std::string& feature,
                   const std::string& sketchKey, std::string* error) {
    if (profile.empty()) {
        fail(error, "nothing to revolve");
        return {};
    }
    if (std::abs(angle) < 1e-7) {
        fail(error, "the angle is zero");
        return {};
    }
    const bool full = std::abs(angle) > kTwoPi - 1e-9;
    NamedShape result;
    for (const TopoDS_Face& face : profile.faces) {
        try {
            BRepPrimAPI_MakeRevol revol(face, axis, full ? kTwoPi : angle, true);
            revol.Build();
            if (!revol.IsDone()) {
                fail(error, kNoReason);
                return {};
            }
            NamedShape part;
            part.shape = revol.Shape();
            for (const auto& [edge, curve] : profile.edges) {
                const auto& generated = revol.Generated(edge);
                for (auto it = generated.cbegin(); it != generated.cend(); ++it) {
                    if (it->ShapeType() == TopAbs_FACE) {
                        part.add(TopoDS::Face(*it), feature + "/Side(" + sketchKey + ":" + std::to_string(curve) + ")");
                    }
                }
            }
            if (!full) {
                part.add(TopoDS::Face(revol.FirstShape()), feature + "/StartCap");
                part.add(TopoDS::Face(revol.LastShape()), feature + "/EndCap");
            }
            orientAsInShape(part);
            if (!isValid(part.shape)) {
                fail(error, "the revolved body is not valid (does the profile cross the axis?)");
                return {};
            }
            if (result.isNull()) {
                result = std::move(part);
                continue;
            }
            result = fuse(result, part, error);
            if (result.isNull()) {
                return {};
            }
        } catch (const Standard_Failure& e) {
            fail(error, thrown(e));
            return {};
        }
    }
    return result;
}

namespace {

// Offsets of free-form bodies can take minutes before they fail (a lofted handle shelled inwards: nine
// minutes, the program frozen meanwhile). Each try gets kOffsetSeconds; a try that would have needed
// longer fails as if it could not be made.
constexpr double kOffsetSeconds = 8.0;

// The library now and then loses the outline of a hole in a face next to the edges it rounds, though the
// hole's wall is still there: puts those outlines back.
template <class Maker>
void restoreHoles(Maker& op, const NamedShape& body, NamedShape& result) {
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> sides;
    TopExp::MapShapesAndAncestors(result.shape, TopAbs_EDGE, TopAbs_FACE, sides);
    const auto open = [&sides](const TopoDS_Shape& edge) {
        const auto* faces = sides.Seek(edge);
        return faces && faces->Extent() == 1 && !BRep_Tool::IsClosed(TopoDS::Edge(edge), TopoDS::Face(faces->First()));
    };
    Handle(ShapeBuild_ReShape) swap = new ShapeBuild_ReShape;
    std::vector<std::pair<TopoDS_Face, TopoDS_Face>> swapped;
    for (TopExp_Explorer f(body.shape, TopAbs_FACE); f.More(); f.Next()) {
        const TopoDS_Face& face = TopoDS::Face(f.Current());
        const TopoDS_Wire outer = BRepTools::OuterWire(face);
        std::vector<TopoDS_Wire> lost;
        for (TopoDS_Iterator w(face.Oriented(TopAbs_FORWARD)); w.More(); w.Next()) {
            if (w.Value().ShapeType() != TopAbs_WIRE || w.Value().IsSame(outer)) {
                continue;
            }
            bool all = true;
            for (TopExp_Explorer e(w.Value(), TopAbs_EDGE); e.More() && all; e.Next()) {
                all = open(e.Current());
            }
            if (all) {
                lost.push_back(TopoDS::Wire(w.Value()));
            }
        }
        if (lost.empty()) {
            continue;
        }
        std::vector<TopoDS_Face> images;
        for (const TopoDS_Shape& image : op.Modified(face)) {
            images.push_back(TopoDS::Face(image));
        }
        for (TopoDS_Face& image : images) {
            TopoDS_Face mended = TopoDS::Face(image.EmptyCopied().Oriented(TopAbs_FORWARD));
            BRep_Builder builder;
            for (TopoDS_Iterator w(image.Oriented(TopAbs_FORWARD)); w.More(); w.Next()) {
                builder.Add(mended, w.Value());
            }
            bool changed = false;
            for (const TopoDS_Wire& wire : lost) {
                const TopoDS_Vertex corner = TopoDS::Vertex(TopExp_Explorer(wire, TopAbs_VERTEX).Current());
                if (BRepClass_FaceClassifier(image, BRep_Tool::Pnt(corner), 1e-7).State() == TopAbs_IN) {
                    builder.Add(mended, wire);
                    changed = true;
                }
            }
            if (changed) {
                mended.Orientation(image.Orientation());
                swap->Replace(image, mended);
                swapped.emplace_back(image, mended);
            }
        }
    }
    if (swapped.empty()) {
        return;
    }
    const TopoDS_Shape mended = swap->Apply(result.shape);
    for (TopExp_Explorer it(mended, TopAbs_SHELL); it.More(); it.Next()) {
        if (!BRep_Tool::IsClosed(it.Current())) {
            return;
        }
    }
    if (!isValid(mended)) {
        return;
    }
    result.shape = mended;
    for (auto& [face, name] : result.faces) {
        for (const auto& [was, now] : swapped) {
            if (face.IsSame(was)) {
                face = now;
                break;
            }
        }
    }
    orientAsInShape(result);
}

// How far an edge's curve and its trace on a face are apart at the most, wherever along them.
double gapBetween(const TopoDS_Edge& edge, const TopoDS_Face& face) {
    constexpr int kSamples = 100;
    double first = 0.0, last = 0.0, from = 0.0, to = 0.0;
    const Handle(Geom2d_Curve) flat = BRep_Tool::CurveOnSurface(edge, face, first, last);
    const Handle(Geom_Curve) curve = BRep_Tool::Curve(edge, from, to);
    const Handle(Geom_Surface) surface = BRep_Tool::Surface(face);
    if (flat.IsNull() || curve.IsNull() || surface.IsNull()) {
        return 0.0;
    }
    std::vector<gp_Pnt> trace, line;
    for (int i = 0; i <= kSamples; ++i) {
        const gp_Pnt2d at = flat->Value(first + (last - first) * i / kSamples);
        trace.push_back(surface->Value(at.X(), at.Y()));
        line.push_back(curve->Value(from + (to - from) * i / kSamples));
    }
    const auto farthest = [](const std::vector<gp_Pnt>& points, const std::vector<gp_Pnt>& path) {
        double most = 0.0;
        for (const gp_Pnt& p : points) {
            double least = std::numeric_limits<double>::max();
            for (size_t i = 0; i + 1 < path.size(); ++i) {
                const gp_Vec along(path[i], path[i + 1]), here(path[i], p);
                const double length = along.SquareMagnitude();
                least = std::min(least, (here - along * (length > 0.0 ? std::clamp(here.Dot(along) / length, 0.0, 1.0) : 0.0)).SquareMagnitude());
            }
            most = std::max(most, least);
        }
        return std::sqrt(most);
    };
    return std::max(farthest(trace, line), farthest(line, trace));
}

// Whether a round or bevel of `size` came out wrong though the library finds nothing amiss: it takes any gap
// between a face and its edge as long as the edge's tolerance says so, and does not look where a curve runs to.
bool cameOutWrong(const TopoDS_Shape& body, const TopoDS_Shape& made, double size) {
    // The largest gaps that look right, in sizes. Small rounds have wider ones, as wide as the curves of a loft or
    // a spline give them where a round runs out; so up to a tenth of a millimetre or so is fine for those too.
    constexpr double kMostGap = 0.25, kMostSmallGap = 0.6, kSmallGap = 0.12;
    constexpr double kMostCorner = 1.0, kMostSmallCorner = 1.25, kSmallCorner = 0.25; // where several rounds end and do not quite meet
    constexpr double kLeastGap = 0.01;   // mm, for the smallest of all: the library works to 1e-4
    constexpr double kDoubtful = 0.05;   // sizes: with no wider tolerance than this all is well
    constexpr double kGrowth = 0.1;      // sizes: a round or bevel stays within the box round the body
    constexpr double kFarPole = 1000.0;  // lengths of the curve
    constexpr int kSamples = 16;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> before, now;
    TopExp::MapShapes(body, before);
    TopExp::MapShapes(made, now);
    const auto toleranceOf = [](const TopoDS_Shape& s) {
        return s.ShapeType() == TopAbs_EDGE     ? BRep_Tool::Tolerance(TopoDS::Edge(s))
               : s.ShapeType() == TopAbs_VERTEX ? BRep_Tool::Tolerance(TopoDS::Vertex(s))
                                                : 0.0;
    };
    double had = 0.0;
    for (const TopoDS_Shape& s : before) {
        had = std::max(had, toleranceOf(s));
    }
    const double most = std::max({kMostGap * size, std::min(kMostSmallGap * size, kSmallGap), kLeastGap, 2.0 * had});
    const double mostAtCorner = std::max({kMostCorner * size, std::min(kMostSmallCorner * size, kSmallCorner), most});
    double widest = 0.0;
    for (const TopoDS_Shape& s : now) {
        if (before.Contains(s)) {
            continue;
        }
        const double tolerance = toleranceOf(s);
        if (s.ShapeType() == TopAbs_VERTEX && tolerance > mostAtCorner) {
            return true;
        }
        widest = std::max(widest, tolerance);
    }
    Bnd_Box box;
    BRepBndLib::Add(body, box);
    box.Enlarge(size + most);
    Bnd_Box close; // for a closer look, which takes longer
    if (widest > std::max(kDoubtful * size, 2.0 * had)) {
        BRepBndLib::AddOptimal(body, close, false, false);
        close.Enlarge(kGrowth * size + kLeastGap + had);
    }
    for (const TopoDS_Shape& s : now) {
        if (s.ShapeType() != TopAbs_FACE || before.Contains(s)) {
            continue;
        }
        const TopoDS_Face& face = TopoDS::Face(s);
        const Handle(Geom_Surface) surface = BRep_Tool::Surface(face);
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
            double first = 0.0, last = 0.0;
            const Handle(Geom2d_Curve) flat = BRep_Tool::CurveOnSurface(edge, face, first, last);
            if (flat.IsNull() || surface.IsNull()) {
                continue;
            }
            // The tolerance is often much wider than the gap it is for.
            if (!before.Contains(edge) && toleranceOf(edge) > most && gapBetween(edge, face) > most) {
                return true;
            }
            const gp_Pnt2d start = flat->Value(first);
            double length = 0.0;
            for (int i = 0; i <= kSamples; ++i) {
                const gp_Pnt2d at = flat->Value(first + (last - first) * i / kSamples);
                length = std::max(length, start.Distance(at));
                const gp_Pnt on = surface->Value(at.X(), at.Y());
                if (box.IsOut(on) || (!close.IsVoid() && close.IsOut(on))) {
                    return true;
                }
            }
            Handle(Geom2d_Curve) basis = flat;
            if (const auto trimmed = occ::down_cast<Geom2d_TrimmedCurve>(basis); !trimmed.IsNull()) {
                basis = trimmed->BasisCurve();
            }
            if (const auto spline = occ::down_cast<Geom2d_BSplineCurve>(basis); !spline.IsNull()) {
                for (int i = 1; i <= spline->NbPoles(); ++i) {
                    if (!(start.Distance(spline->Pole(i)) <= kFarPole * (length + size))) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

// Runs a fillet/chamfer maker and names its result; `role` names the new faces. `size`: its radius or widest side.
// `wrong` is set when it was made, but not right.
template <class Maker>
NamedShape finishEdgeOp(Maker& op, const NamedShape& body, double size, const std::string& feature, const std::string& role,
                        const char* what, std::string* error, bool* wrong = nullptr) {
    Handle(Watch) watch = new Watch();
    op.Build(watch->Start());
    if (!op.IsDone()) {
        fail(error, watch->stopped() ? std::string(kStopped)
                                     : std::string("the ") + what +
                                           " could not be made (is it too large for the faces next to the edge?)");
        return {};
    }
    NamedShape r;
    r.shape = singleSolidOrSelf(op.Shape());
    carryNames(op, body, r);
    nameGenerated(op, body, r, feature, role);
    bool valid = isValid(r.shape);
    if (!valid) {
        restoreHoles(op, body, r);
        valid = isValid(r.shape);
    }
    const bool cannotBe = valid && cameOutWrong(body.shape, r.shape, size);
    if (wrong) {
        *wrong = cannotBe;
    }
    if (!valid || cannotBe) {
        fail(error, std::string("the ") + what + " made an invalid body (try a smaller size)");
        return {};
    }
    return r;
}

// A radius or distance of an edge operation: more than zero, and no larger than the largest model
// (far larger ones made the modelling library recurse until the stack ran out).
bool usableSize(double size, const char* what, std::string* error) {
    if (!(size > 1e-7)) {
        fail(error, std::string("the ") + what + " must be more than zero");
        return false;
    }
    if (size > kModelLimit) {
        fail(error, std::string("the ") + what + " is larger than the largest model (1 km)");
        return false;
    }
    return true;
}

} // namespace

namespace {

// Where the edges end on a rim rounded earlier (the uprights of a box after its top), the library cannot
// end a round as large as the rim's in the rim's mitred corner; the other way about it can. So: the body
// without the rim's round, these edges, and the rim again. Null when that is not the case or does not work.
NamedShape filletBeforeEarlier(const NamedShape& body, const std::vector<TopoDS_Edge>& edges, double radius,
                               const std::string& feature) {
    constexpr std::string_view kBlend = "/Blend(";
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> around;
    TopExp::MapShapesAndAncestors(body.shape, TopAbs_VERTEX, TopAbs_FACE, around);
    std::string earlier; // the feature that rounded the rim
    for (const TopoDS_Edge& edge : edges) {
        for (TopExp_Explorer v(edge, TopAbs_VERTEX); v.More(); v.Next()) {
            const auto* faces = around.Seek(v.Current());
            if (!faces) {
                continue;
            }
            for (const TopoDS_Shape& face : *faces) {
                for (const std::string& name : body.namesOf(TopoDS::Face(face))) {
                    const size_t at = name.find(kBlend);
                    if (at == std::string::npos || name.find('(') < at) {
                        continue;
                    }
                    if (!earlier.empty() && name.compare(0, at, earlier) != 0) {
                        return {};
                    }
                    earlier = name.substr(0, at);
                }
            }
        }
    }
    if (earlier.empty()) {
        return {};
    }
    std::map<std::string, double> radii; // the edges it rounded
    BRepAlgoAPI_Defeaturing op;
    op.SetShape(body.shape);
    for (const auto& [face, name] : body.faces) {
        if (name.compare(0, earlier.size() + 1, earlier + "/") != 0) {
            continue;
        }
        const BRepAdaptor_Surface surface(face);
        const double r = surface.GetType() == GeomAbs_Cylinder ? surface.Cylinder().Radius()
                         : surface.GetType() == GeomAbs_Torus  ? surface.Torus().MinorRadius()
                         : surface.GetType() == GeomAbs_Sphere ? surface.Sphere().Radius()
                                                               : 0.0;
        if (!(r > 0.0)) {
            return {}; // of no one radius
        }
        if (name.compare(earlier.size(), kBlend.size(), kBlend) == 0 && name.back() == ')') {
            const size_t from = earlier.size() + kBlend.size();
            radii[name.substr(from, name.size() - from - 1)] = r;
        }
        op.AddFaceToRemove(face);
    }
    op.SetToFillHistory(true);
    Handle(Watch) watch = new Watch(kOffsetSeconds);
    op.Build(watch->Start());
    if (!op.IsDone() || op.HasErrors()) {
        return {};
    }
    NamedShape plain;
    plain.shape = singleSolidOrSelf(op.Shape());
    carryNames(op, body, plain);
    if (!hasSolid(plain.shape) || !isValid(plain.shape)) {
        return {};
    }
    const auto middle = [](const TopoDS_Edge& e) {
        const BRepAdaptor_Curve curve(e);
        return curve.Value(0.5 * (curve.FirstParameter() + curve.LastParameter()));
    };
    std::vector<TopoDS_Edge> now;
    for (const TopoDS_Edge& edge : edges) {
        const std::string name = edgeName(body, edge);
        TopoDS_Edge found;
        for (TopExp_Explorer it(plain.shape, TopAbs_EDGE); it.More() && !name.empty(); it.Next()) {
            const TopoDS_Edge& candidate = TopoDS::Edge(it.Current());
            if (!BRep_Tool::Degenerated(candidate) && edgeName(plain, candidate) == name &&
                (found.IsNull() || middle(candidate).Distance(middle(edge)) < middle(found).Distance(middle(edge)))) {
                found = candidate;
            }
        }
        if (found.IsNull()) {
            return {};
        }
        now.push_back(found);
    }
    const NamedShape uprights = fillet(plain, now, radius, feature, nullptr, 0.0, 0.0);
    if (uprights.isNull()) {
        return {};
    }
    RoundMaker rim(uprights.shape);
    std::set<std::string> done;
    double largest = 0.0;
    for (const auto& [name, r] : radii) {
        largest = std::max(largest, r);
    }
    for (TopExp_Explorer it(uprights.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        if (const auto r = radii.find(edgeName(uprights, edge)); r != radii.end()) {
            done.insert(r->first);
            if (rim.Contour(edge) == 0) {
                rim.Add(r->second, edge);
            }
        }
    }
    return done.size() == radii.size() ? finishEdgeOp(rim, uprights, largest, earlier, "Blend", "fillet", nullptr) : NamedShape();
}

// A full round: the edges run in pairs along the two sides of narrow faces that are exactly two radii
// wide (the rim of a plate), so the rounds meet in the middle and nothing of the face is left. The library
// cannot make a round that uses up a face. Here each edge gets a cutter of its own, a square corner less a
// quarter circle, moved along the line or turned round the axis of the circle it is. Null where an edge has
// no partner, the faces beside it are not square to one another or it is of another kind.
NamedShape fullRound(const NamedShape& body, const std::vector<TopoDS_Edge>& edges, double radius, const std::string& feature) {
    struct Along {
        TopoDS_Edge edge;
        TopoDS_Face face; // the narrow one
        gp_Pnt start;
        gp_Dir acrossFace, acrossSide;
        std::optional<gp_Ax1> axis; // of a circle
        double from = 0.0, to = 0.0;
        gp_Vec way; // of a line
    };
    const auto outOf = [](const TopoDS_Face& face, const TopoDS_Edge& edge, double at) -> std::optional<gp_Dir> {
        const gp_Pnt2d uv = BRepAdaptor_Curve2d(edge, face).Value(at);
        gp_Pnt p;
        gp_Vec du, dv;
        BRepAdaptor_Surface(face).D1(uv.X(), uv.Y(), p, du, dv);
        const gp_Vec n = du.Crossed(dv) * (face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0);
        return n.Magnitude() < 1e-12 ? std::nullopt : std::optional<gp_Dir>(gp_Dir(n));
    };
    std::vector<Along> found;
    for (const TopoDS_Edge& edge : edges) {
        const BRepAdaptor_Curve curve(edge);
        const bool line = curve.GetType() == GeomAbs_Line;
        const std::vector<TopoDS_Face> sides = adjacentFaces(body.shape, edge);
        if ((!line && curve.GetType() != GeomAbs_Circle) || sides.size() != 2) {
            return {};
        }
        // Its partner: another of the edges, two radii away right across one of the faces beside it.
        std::optional<Along> here;
        for (int k = 0; k < 2 && !here; ++k) {
            const TopoDS_Face& face = sides[static_cast<size_t>(k)];
            const double first = curve.FirstParameter();
            const auto outFace = outOf(face, edge, first), outSide = outOf(sides[static_cast<size_t>(1 - k)], edge, first);
            if (!outFace || !outSide || std::abs(outFace->Dot(*outSide)) > 1e-7) {
                continue;
            }
            const gp_Pnt start = curve.Value(first);
            const gp_Pnt across = start.Translated(gp_Vec(*outSide) * (-2.0 * radius));
            const bool partner = std::any_of(edges.begin(), edges.end(), [&](const TopoDS_Edge& other) {
                const std::vector<TopoDS_Face> beside = adjacentFaces(body.shape, other);
                if (other.IsSame(edge) || std::none_of(beside.begin(), beside.end(), [&](const TopoDS_Face& b) { return b.IsSame(face); })) {
                    return false;
                }
                BRepExtrema_DistShapeShape gap(BRepBuilderAPI_MakeVertex(across).Vertex(), other);
                return gap.IsDone() && gap.Value() < 1e-6 * std::max(1.0, radius);
            });
            if (!partner) {
                continue;
            }
            Along a{edge, face, start, outSide->Reversed(), outFace->Reversed(), {}, 0.0, 0.0, {}};
            if (line) {
                a.way = gp_Vec(start, curve.Value(curve.LastParameter()));
            } else {
                a.axis = curve.Circle().Axis();
                a.from = first;
                a.to = curve.LastParameter();
                const bool round = std::abs(a.acrossSide.Dot(a.axis->Direction())) < 1e-7; // a rim, not a hole's floor
                const double inwards = gp_Vec(start, a.axis->Location()).Dot(gp_Vec(a.acrossSide));
                if (!round || (inwards > 0.0 && inwards < radius - 1e-7)) {
                    return {};
                }
            }
            here = a;
        }
        if (!here) {
            return {};
        }
        found.push_back(*here);
    }
    NamedShape tool;
    BRep_Builder builder;
    TopoDS_Compound cutters;
    builder.MakeCompound(cutters);
    std::vector<std::string> gone;
    for (const Along& a : found) {
        const gp_Vec u = gp_Vec(a.acrossFace) * radius, v = gp_Vec(a.acrossSide) * radius;
        const gp_Pnt onFace = a.start.Translated(u), onSide = a.start.Translated(v), centre = onFace.Translated(v);
        const gp_Pnt middle = centre.Translated((u + v) * (-1.0 / std::numbers::sqrt2));
        const TopoDS_Vertex corner = BRepBuilderAPI_MakeVertex(a.start), one = BRepBuilderAPI_MakeVertex(onFace), two = BRepBuilderAPI_MakeVertex(onSide);
        const TopoDS_Edge arc = BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(onFace, middle, onSide).Value(), one, two);
        const TopoDS_Face profile = BRepBuilderAPI_MakeFace(
            BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(corner, one), arc, BRepBuilderAPI_MakeEdge(two, corner)).Wire(), true);
        const std::string name = feature + "/Blend(" + edgeName(body, a.edge) + ")";
        const auto keep = [&](BRepBuilderAPI_MakeShape& op) {
            for (const TopoDS_Shape& face : op.Generated(arc)) {
                if (face.ShapeType() == TopAbs_FACE) {
                    tool.add(TopoDS::Face(face), name);
                }
            }
            builder.Add(cutters, op.Shape());
        };
        if (a.axis) {
            BRepPrimAPI_MakeRevol turned(profile, *a.axis, a.to - a.from);
            keep(turned);
        } else {
            BRepPrimAPI_MakePrism moved(profile, a.way);
            keep(moved);
        }
        for (const std::string& face : body.namesOf(a.face)) {
            gone.push_back(face);
        }
    }
    tool.shape = cutters;
    NamedShape result = cut(body, tool);
    const auto solids = [](const TopoDS_Shape& s) {
        int n = 0;
        for (TopExp_Explorer it(s, TopAbs_SOLID); it.More(); it.Next()) {
            ++n;
        }
        return n;
    };
    if (result.isNull() || solids(result.shape) != solids(body.shape) || !isValid(result.shape) ||
        std::any_of(gone.begin(), gone.end(), [&result](const std::string& face) { return !result.find(face).empty(); })) {
        return {};
    }
    return result;
}

} // namespace

NamedShape fillet(const NamedShape& body, const std::vector<TopoDS_Edge>& edges, double radius,
                  const std::string& feature, std::string* error, double endRadius, double setback) {
    if (edges.empty()) {
        fail(error, "no edges");
        return {};
    }
    if (!usableSize(radius, "radius", error) || (endRadius != 0.0 && !usableSize(endRadius, "end radius", error)) ||
        (setback != 0.0 && !usableSize(setback, "setback", error))) {
        return {};
    }
    const bool variable = endRadius > 0.0 && std::abs(endRadius - radius) > 1e-9;
    try {
        RoundMaker op(body.shape);
        for (const TopoDS_Edge& e : edges) {
            if (!variable) {
                op.Add(radius, e);
            } else if (op.Contour(e) == 0) { // once a chain: the radius runs along all of it
                op.Add(radius, endRadius, e);
                if (op.Closed(op.Contour(e))) {
                    fail(error, "the edges run in a closed loop, which has no end for an end radius");
                    return {};
                }
            }
        }
        std::string why;
        bool wrong = false;
        NamedShape rounded = finishEdgeOp(op, body, std::max(radius, endRadius), feature, "Blend", "fillet", &why, &wrong);
        if (wrong && !variable) {
            // The library goes other ways for the same edges in another order, and for a radius a hair less.
            for (const double r : {radius, std::max(radius - 1e-6, 0.5 * radius)}) {
                RoundMaker again(body.shape);
                std::for_each(edges.rbegin(), edges.rend(), [&](const TopoDS_Edge& e) { again.Add(r, e); });
                rounded = finishEdgeOp(again, body, radius, feature, "Blend", "fillet", &why);
                if (!rounded.isNull() || why == kStopped) {
                    break;
                }
            }
        }
        if (rounded.isNull() && why != kStopped && !variable && setback == 0.0) {
            try {
                rounded = filletBeforeEarlier(body, edges, radius, feature);
                if (rounded.isNull()) {
                    std::vector<TopoDS_Edge> all; // with those that carry the picked ones on
                    for (int c = 1; c <= op.NbContours(); ++c) {
                        for (int i = 1; i <= op.NbEdges(c); ++i) {
                            all.push_back(op.Edge(c, i));
                        }
                    }
                    rounded = fullRound(body, all, radius, feature);
                }
            } catch (const Standard_Failure&) {
                // the first reason stands
            }
        }
        if (rounded.isNull()) {
            fail(error, why);
        }
        if (rounded.isNull() || setback == 0.0) {
            return rounded;
        }
        return setbackCorners(body, rounded, edges, setback, feature, error);
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

bool sharpEdge(const TopoDS_Shape& body, const TopoDS_Edge& edge) {
    if (BRep_Tool::Degenerated(edge)) {
        return false;
    }
    const std::vector<TopoDS_Face> faces = adjacentFaces(body, edge);
    if (faces.size() != 2) {
        return false; // a seam, or an edge on the outside of an open shell
    }
    if (BRep_Tool::Continuity(edge, faces[0], faces[1]) >= GeomAbs_G1) {
        return false;
    }
    // Not marked smooth: compare the outward normals of the two faces half way along the edge.
    try {
        const BRepAdaptor_Curve curve(edge);
        const double t = 0.5 * (curve.FirstParameter() + curve.LastParameter());
        std::array<gp_Vec, 2> normals;
        for (size_t i = 0; i < 2; ++i) {
            const gp_Pnt2d uv = BRepAdaptor_Curve2d(edge, faces[i]).Value(t);
            gp_Pnt p;
            gp_Vec du, dv;
            BRepAdaptor_Surface(faces[i]).D1(uv.X(), uv.Y(), p, du, dv);
            normals[i] = du.Crossed(dv);
            if (normals[i].Magnitude() < 1e-12) {
                return true; // a pole: cannot tell, so treat it as a corner
            }
            if (faces[i].Orientation() == TopAbs_REVERSED) {
                normals[i].Reverse();
            }
        }
        return normals[0].Angle(normals[1]) > 0.5 * std::numbers::pi / 180.0;
    } catch (const Standard_Failure&) {
        return true;
    }
}

NamedShape chamfer(const NamedShape& body, const std::vector<ChamferEdge>& edges, double distance1,
                   double distance2, const std::string& feature, std::string* error) {
    if (edges.empty()) {
        fail(error, "no edges");
        return {};
    }
    if (!usableSize(distance1, "distance", error) ||
        (distance2 > 1e-7 && !usableSize(distance2, "second distance", error))) {
        return {};
    }
    try {
        BevelMaker op(body.shape);
        for (const ChamferEdge& e : edges) {
            if (distance2 > 1e-7 && !e.face.IsNull()) {
                op.Add(distance1, distance2, e.edge, e.face);
            } else {
                op.Add(distance1, e.edge);
            }
        }
        return finishEdgeOp(op, body, std::max(distance1, distance2), feature, "Chamfer", "chamfer", error);
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

NamedShape chamferAngle(const NamedShape& body, const std::vector<ChamferEdge>& edges, double distance,
                        double angleDegrees, const std::string& feature, std::string* error) {
    if (edges.empty()) {
        fail(error, "no edges");
        return {};
    }
    if (!usableSize(distance, "distance", error)) {
        return {};
    }
    if (!(angleDegrees > 1e-3 && angleDegrees < 90.0 - 1e-3)) {
        fail(error, "the angle must be between 0 and 90 degrees");
        return {};
    }
    try {
        BevelMaker op(body.shape);
        for (const ChamferEdge& e : edges) {
            if (e.face.IsNull()) {
                fail(error, "an edge has no face to measure from");
                return {};
            }
            op.AddDA(distance, angleDegrees * std::numbers::pi / 180.0, e.edge, e.face);
        }
        return finishEdgeOp(op, body, distance * std::max(1.0, std::tan(angleDegrees * std::numbers::pi / 180.0)), feature, "Chamfer",
                            "chamfer", error);
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

namespace {


std::vector<TopoDS_Face> collapsingRounds(const TopoDS_Shape& body, double distance);
struct Smoothed {
    NamedShape shape;               // nothing when it did not work
    std::vector<TopoDS_Face> open;  // the open faces in it
};
Smoothed withoutRounds(const NamedShape& body, const std::vector<TopoDS_Face>& openFaces, double distance, bool ends, bool& outOfTime);
NamedShape shellByBooleans(const NamedShape& body, const Smoothed& smoothed,
                           double thickness, bool outward, const std::string& feature, bool& outOfTime, bool& stopped);

constexpr const char* kThickerThanARound = "the walls are thicker than the radius of a curved face they go round (a round, a hole "
                                           "or a pin): make them thinner than that";

// The area of the shape's faces that lie in the plane of `face` and look the same way.
double areaInPlaneOf(const TopoDS_Face& face, const TopoDS_Shape& shape) {
    const auto plane = planeOfFace(face);
    double area = 0.0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); plane && it.More(); it.Next()) {
        const auto other = planeOfFace(TopoDS::Face(it.Current()));
        if (other && other->Axis().Direction().Dot(plane->Axis().Direction()) > 1.0 - 1e-9 &&
            plane->Distance(other->Location()) < 1e-5) {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(it.Current(), props);
            area += props.Mass();
        }
    }
    return area;
}
} // namespace

NamedShape shell(const NamedShape& body, const std::vector<TopoDS_Face>& openFaces, double thickness, bool outward,
                 const std::string& feature, std::string* error) {
    if (openFaces.empty()) {
        fail(error, "no faces to remove");
        return {};
    }
    if (thickness <= 1e-7) {
        fail(error, "the thickness must be more than zero");
        return {};
    }
    NCollection_List<TopoDS_Shape> remove;
    for (const TopoDS_Face& f : openFaces) {
        remove.Append(f);
    }
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> open;
    std::vector<TopoDS_Face> bodyOpen; // as they sit in the body
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> bodyFaces;
    TopExp::MapShapes(body.shape, TopAbs_FACE, bodyFaces);
    for (const TopoDS_Face& f : openFaces) {
        if (const int i = bodyFaces.FindIndex(f); i > 0 && open.Add(bodyFaces(i))) {
            bodyOpen.push_back(TopoDS::Face(bodyFaces(i)));
        }
    }
    if (open.Extent() >= bodyFaces.Extent()) {
        fail(error, "every face would be open, which leaves no walls: keep at least one");
        return {};
    }
    // Walls thicker than the body pass through each other, and what comes out has lost some of the outside it
    // should keep.
    const auto keepsOutside = [&](const NamedShape& r) {
        if (outward) {
            return true;
        }
        double before = 0.0, now = 0.0;
        std::set<std::string> kept;
        NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> counted;
        for (const auto& [face, name] : body.faces) {
            if (!open.Contains(face)) {
                kept.insert(name);
                before += counted.Add(face) ? signatureOf(face).area : 0.0;
            }
        }
        counted.Clear();
        for (const auto& [face, name] : r.faces) {
            now += kept.contains(name) && counted.Add(face) ? signatureOf(face).area : 0.0;
        }
        return std::abs(now - before) <= 1e-4 * before;
    };
    const double distance = outward ? thickness : -thickness;
    constexpr double kMostSeconds = 30.0; // for all the tries together
    const TimeLimit limit(kMostSeconds);
    if (!collapsingRounds(body.shape, distance).empty()) {
        // The walls close up behind a round no larger than they are thick, as if it were not there. The
        // library's offset turns it inside out instead, and calls that a body.
        bool outOfTime = false, stopped = false;
        NamedShape r;
        for (const bool ends : {false, true}) {
            if (outOfTime) {
                break; // the other way takes as long
            }
            if (const Smoothed smoothed = withoutRounds(body, bodyOpen, distance, ends, outOfTime); r.isNull() && !stopped && !smoothed.shape.isNull()) {
                r = shellByBooleans(body, smoothed, thickness, outward, feature, outOfTime, stopped);
            }
        }
        if (r.isNull()) {
            fail(error, stopped ? kStopped : kThickerThanARound);
        }
        return r;
    }
    // Sharp wall corners first (as drawn); rounded joins where sharp ones cannot be built (faces
    // that meet tangentially). OCCT's full intersection mode is slower but copes with more shapes.
    const std::pair<GeomAbs_JoinType, bool> attempts[] = {
        {GeomAbs_Intersection, false}, {GeomAbs_Intersection, true}, {GeomAbs_Arc, true}, {GeomAbs_Arc, false}};
    bool outOfTime = false;
    for (const auto& [join, intersect] : attempts) {
        if (outOfTime && join == GeomAbs_Intersection) {
            continue; // the same again, only slower
        }
        try {
            BRepOffsetAPI_MakeThickSolid op;
            Handle(Watch) watch = new Watch(kOffsetSeconds);
            op.MakeThickSolidByJoin(body.shape, remove, outward ? thickness : -thickness, 1e-4, BRepOffset_Skin,
                                    intersect, false, join, false, watch->Start());
            if (watch->stopped()) {
                fail(error, kStopped);
                return {};
            }
            if (!op.IsDone()) {
                outOfTime = outOfTime || watch->ranOut();
                continue;
            }
            NamedShape r;
            r.shape = singleSolidOrSelf(op.Shape());
            if (!hasSolid(r.shape) || !isValid(r.shape)) {
                continue;
            }
            carryNames(op, body, r);
            if (!keepsOutside(r)) {
                continue;
            }
            // Walls: the offset of each face that stays.
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
            TopExp::MapShapes(r.shape, TopAbs_FACE, inResult);
            for (const auto& [face, name] : body.faces) {
                const auto& generated = op.Generated(face);
                for (auto it = generated.cbegin(); it != generated.cend(); ++it) {
                    if (it->ShapeType() == TopAbs_FACE) {
                        if (const int i = inResult.FindIndex(*it); i > 0 && r.namesOf(inResult(i)).empty()) {
                            r.add(TopoDS::Face(inResult(i)), feature + "/Wall(" + name + ")");
                        }
                    }
                }
            }
            nameGenerated(op, body, r, feature, "Rim");
            // Walls that cannot fit make OCCT hand the body back unchanged: no walls, same volume.
            const std::string wall = feature + "/Wall(";
            const bool hasWalls = std::any_of(r.faces.begin(), r.faces.end(),
                                              [&](const auto& named) { return named.second.rfind(wall, 0) == 0; });
            GProp_GProps before, after;
            BRepGProp::VolumeProperties(body.shape, before);
            BRepGProp::VolumeProperties(r.shape, after);
            if (!hasWalls || std::abs(after.Mass() - before.Mass()) <= 1e-9 * std::max(1.0, before.Mass())) {
                continue;
            }
            // Or hollow it and leave it closed.
            if (std::any_of(bodyOpen.begin(), bodyOpen.end(), [&](const TopoDS_Face& face) {
                    const double was = areaInPlaneOf(face, body.shape);
                    return !outward && was > 0.0 && areaInPlaneOf(face, r.shape) > was * (1.0 - 1e-6);
                })) {
                continue;
            }
            // Anything still unnamed (OCCT gives no history for some joins): numbered in face order.
            int unnamed = 0;
            for (int i = 1; i <= inResult.Extent(); ++i) {
                if (r.namesOf(inResult(i)).empty()) {
                    r.add(TopoDS::Face(inResult(i)), feature + "/Face" + std::to_string(++unnamed));
                }
            }
            return r;
        } catch (const Standard_Failure&) {
            // try the next way
        }
    }
    bool stopped = false;
    if (NamedShape r = shellByBooleans(body, {body, bodyOpen}, thickness, outward, feature, outOfTime, stopped); !r.isNull() && keepsOutside(r)) {
        return r;
    }
    if (stopped) {
        fail(error, kStopped);
        return {};
    }
    fail(error, outOfTime ? "the modelling library was stopped after trying for too long (are the walls too thick "
                            "for the body?)"
                          : "the shell could not be made (are the walls too thick for the body?)");
    return {};
}

NamedShape draft(const NamedShape& body, const std::vector<TopoDS_Face>& faces, const gp_Pln& neutral,
                 const gp_Dir& pull, double angleDegrees, const std::string& feature, std::string* error) {
    if (faces.empty()) {
        fail(error, "no faces to draft");
        return {};
    }
    if (!(std::abs(angleDegrees) >= 1e-6 && std::abs(angleDegrees) < 89.0)) {
        fail(error, "the angle must be between 0 and 89 degrees");
        return {};
    }
    for (const TopoDS_Face& face : faces) {
        const GeomAbs_SurfaceType type = BRepAdaptor_Surface(face).GetType();
        if (type != GeomAbs_Plane && type != GeomAbs_Cylinder && type != GeomAbs_Cone) {
            fail(error, "only flat, cylindrical and conical faces can be drafted");
            return {};
        }
        if (type == GeomAbs_Plane) {
            const gp_Dir n = BRepAdaptor_Surface(face).Plane().Axis().Direction();
            if (std::abs(n.Dot(pull)) > 1.0 - 1e-9) {
                fail(error, "faces parallel to the neutral plane cannot be drafted");
                return {};
            }
        }
    }
    try {
        BRepOffsetAPI_DraftAngle op(body.shape);
        const double angle = angleDegrees * std::numbers::pi / 180.0;
        for (const TopoDS_Face& face : faces) {
            // A face tangent to one added before has been added with it.
            const auto& added = op.ModifiedFaces();
            if (std::any_of(added.cbegin(), added.cend(), [&](const TopoDS_Shape& s) { return s.IsSame(face); })) {
                continue;
            }
            op.Add(face, pull, angle, neutral);
            if (!op.AddDone()) {
                fail(error, "a face could not be tilted at this angle");
                return {};
            }
        }
        Handle(Watch) watch = new Watch();
        op.Build(watch->Start());
        if (!op.IsDone()) {
            fail(error, watch->stopped() ? kStopped : "the drafted faces do not meet up (try a smaller angle)");
            return {};
        }
        NamedShape r;
        r.shape = singleSolidOrSelf(op.Shape());
        if (!hasSolid(r.shape) || !isValid(r.shape)) {
            fail(error, "the drafted body is not valid (try a smaller angle)");
            return {};
        }
        // Every face keeps its name: the tilted ones and their neighbours are modified, not new.
        // (The draft's history answers through ModifiedShape, not Modified.)
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
        TopExp::MapShapes(r.shape, TopAbs_FACE, inResult);
        for (const auto& [face, name] : body.faces) {
            TopoDS_Shape now;
            try {
                now = op.ModifiedShape(face);
            } catch (const Standard_Failure&) {
                continue; // not part of the body any more
            }
            if (const int i = now.IsNull() ? 0 : inResult.FindIndex(now); i > 0) {
                r.add(TopoDS::Face(inResult(i)), name);
            }
        }
        // Anything left unnamed (faces the draft had to rebuild): numbered in face order.
        int unnamed = 0;
        for (TopExp_Explorer ex(r.shape, TopAbs_FACE); ex.More(); ex.Next()) {
            if (r.namesOf(ex.Current()).empty()) {
                r.add(TopoDS::Face(ex.Current()), feature + "/Face" + std::to_string(++unnamed));
            }
        }
        return r;
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

namespace {

// An extrusion of circles drafted: the cones themselves. The library's draft gives up on a cone that
// narrows to less than a twentieth. Null when it is not made of circles only.
NamedShape draftedCircles(const NamedShape& extrusion, const gp_Pln& neutral, const gp_Dir& pull, double slope, std::string* error) {
    std::vector<NamedShape> solids;
    for (TopExp_Explorer each(extrusion.shape, TopAbs_SOLID); each.More(); each.Next()) {
        struct Wall {
            gp_Ax1 axis;
            double radius = 0.0;
            bool outer = false;
            std::string name;
        };
        std::vector<Wall> walls;
        double low = 1e300, high = -1e300;
        std::string lowName, highName;
        for (TopExp_Explorer it(each.Current(), TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face& face = TopoDS::Face(it.Current());
            const std::vector<std::string> names = extrusion.namesOf(face);
            const std::string name = names.empty() ? std::string() : names.front();
            const BRepAdaptor_Surface surface(face);
            if (surface.GetType() == GeomAbs_Plane && surface.Plane().Axis().Direction().IsParallel(pull, 1e-9)) {
                const double at = gp_Vec(neutral.Location(), surface.Plane().Location()).Dot(gp_Vec(pull));
                if (at < low) {
                    low = at;
                    lowName = name;
                }
                if (at > high) {
                    high = at;
                    highName = name;
                }
            } else if (surface.GetType() == GeomAbs_Cylinder && surface.Cylinder().Axis().Direction().IsParallel(pull, 1e-9) &&
                       surface.LastUParameter() - surface.FirstUParameter() > 2.0 * std::numbers::pi - 1e-9) {
                Wall wall{surface.Cylinder().Axis(), surface.Cylinder().Radius(), false, name};
                gp_Pnt p;
                gp_Vec du, dv;
                surface.D1(surface.FirstUParameter(), surface.FirstVParameter(), p, du, dv);
                const gp_Vec out = du.Crossed(dv) * (face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0);
                wall.outer = out.Dot(gp_Vec(ElCLib::Value(ElCLib::Parameter(gp_Lin(wall.axis), p), gp_Lin(wall.axis)), p)) > 0.0;
                walls.push_back(wall);
            } else {
                return {};
            }
        }
        std::stable_sort(walls.begin(), walls.end(), [](const Wall& a, const Wall& b) { return a.outer && !b.outer; });
        if (walls.empty() || !walls.front().outer || !(high - low > 1e-9)) {
            return {};
        }
        // A hole that grows into the outline round it leaves nothing between them from there on.
        for (const Wall& hole : walls) {
            const Wall& rim = walls.front();
            const double between = rim.radius - hole.radius - gp_Lin(rim.axis).Distance(hole.axis.Location());
            if (!hole.outer && between - 2.0 * slope * (slope > 0.0 ? high : low) < 1e-6) {
                char text[160];
                std::snprintf(text, sizeof text, "the wall between two circles would close %.4g mm from the sketch: use a smaller depth or angle",
                              between / (2.0 * std::abs(slope)));
                fail(error, text);
                return {};
            }
        }
        NamedShape solid;
        for (const Wall& wall : walls) {
            const double lean = wall.outer ? -slope : slope;
            const double r0 = wall.radius + lean * low, r1 = wall.radius + lean * high;
            const double along = gp_Vec(neutral.Location(), wall.axis.Location()).Dot(gp_Vec(pull));
            const gp_Pnt foot = wall.axis.Location().Translated(gp_Vec(pull) * (low - along));
            NamedShape cone;
            cone.shape = BRepPrimAPI_MakeCone(gp_Ax2(foot, pull), r0, r1, high - low).Shape();
            for (TopExp_Explorer it(cone.shape, TopAbs_FACE); it.More(); it.Next()) {
                const TopoDS_Face& face = TopoDS::Face(it.Current());
                const BRepAdaptor_Surface surface(face);
                if (surface.GetType() == GeomAbs_Plane) {
                    const double at = gp_Vec(foot, surface.Plane().Location()).Dot(gp_Vec(pull));
                    cone.add(face, at < (high - low) / 2.0 ? lowName : highName);
                } else {
                    cone.add(face, wall.name);
                }
            }
            solid = wall.outer ? cone : cut(solid, cone, error);
            if (solid.isNull()) {
                return {};
            }
        }
        solids.push_back(std::move(solid));
    }
    return solids.empty() ? NamedShape() : together(std::move(solids));
}

// How far from the neutral plane the first round side of an extrusion closes to a point when it is drafted,
// if it does within the extrusion: past it the side would open again.
std::optional<double> closesAt(const std::vector<TopoDS_Face>& sides, const gp_Pln& neutral, const gp_Dir& pull, double slope) {
    std::optional<double> first;
    for (const TopoDS_Face& face : sides) {
        const BRepAdaptor_Surface surface(face);
        if (surface.GetType() != GeomAbs_Cylinder || !surface.Cylinder().Axis().Direction().IsParallel(pull, 1e-9)) {
            continue;
        }
        const double u = surface.FirstUParameter(), radius = surface.Cylinder().Radius();
        const double a = gp_Vec(neutral.Location(), surface.Value(u, surface.FirstVParameter())).Dot(gp_Vec(pull));
        const double b = gp_Vec(neutral.Location(), surface.Value(u, surface.LastVParameter())).Dot(gp_Vec(pull));
        gp_Pnt p;
        gp_Vec du, dv;
        surface.D1(u, surface.FirstVParameter(), p, du, dv);
        const gp_Vec out = du.Crossed(dv) * (face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0);
        const gp_Lin axis(surface.Cylinder().Axis());
        const bool outer = out.Dot(gp_Vec(ElCLib::Value(ElCLib::Parameter(axis, p), axis), p)) > 0.0;
        const double lean = outer ? -slope : slope;
        if (radius + lean * (lean > 0.0 ? std::min(a, b) : std::max(a, b)) < 1e-6) {
            first = std::min(first.value_or(1e300), radius / std::abs(slope));
        }
    }
    return first;
}

} // namespace

NamedShape draftExtrusion(const NamedShape& extrusion, const std::vector<TopoDS_Face>& sides, const gp_Pln& neutral,
                          const gp_Dir& pull, double angleDegrees, const std::string& feature, std::string* error) {
    const double slope = std::tan(angleDegrees * std::numbers::pi / 180.0);
    // A cone past its point would come out as two, tip to tip.
    std::string closes;
    if (const std::optional<double> at = closesAt(sides, neutral, pull, slope)) {
        char text[160];
        std::snprintf(text, sizeof text, "a round side would close to a point %.4g mm from the sketch: use a smaller depth or angle", *at);
        fail(error, text);
        return {};
    }
    const NamedShape circles = draftedCircles(extrusion, neutral, pull, slope, &closes);
    if (circles.isNull() && !closes.empty()) {
        fail(error, closes);
        return {};
    }
    std::string why;
    NamedShape drafted = draft(extrusion, sides, neutral, pull, angleDegrees, feature, &why);
    if (drafted.isNull()) {
        if (circles.isNull()) {
            fail(error, why);
            return {};
        }
        drafted = circles;
    }
    std::vector<NamedShape> solids;
    for (TopExp_Explorer it(drafted.shape, TopAbs_SOLID); it.More(); it.Next()) {
        NamedShape one;
        one.shape = it.Current();
        if (overlapsItself(one.shape)) {
            fail(error, "the sides would run through each other: use a smaller angle or depth");
            return {};
        }
        for (TopExp_Explorer f(one.shape, TopAbs_FACE); f.More(); f.Next()) {
            for (const std::string& name : drafted.namesOf(TopoDS::Face(f.Current()))) {
                one.add(TopoDS::Face(f.Current()), name);
            }
        }
        solids.push_back(std::move(one));
    }
    // Outlines side by side that lean into each other.
    for (size_t i = 0; i < solids.size(); ++i) {
        for (size_t j = i + 1; j < solids.size(); ++j) {
            if (touches(solids[i].shape, solids[j].shape)) {
                return fuseInPairs(std::move(solids), error);
            }
        }
    }
    return drafted;
}

// `face`'s surface made large enough to cut right across anything within `reach` of `centre`:
// a plane as a big square, a cylinder or cone all round and far along (a cone stops at its apex),
// a sphere or torus whole. Other surfaces: the face itself.
TopoDS_Face extendedFace(const TopoDS_Face& face, const gp_Pnt& centre, double reach) {
    const BRepAdaptor_Surface s(face);
    const double turn = 2.0 * std::numbers::pi;
    switch (s.GetType()) {
    case GeomAbs_Plane: {
        const gp_Pln plane = s.Plane();
        double u = 0.0, v = 0.0;
        ElSLib::Parameters(plane, centre, u, v);
        return BRepBuilderAPI_MakeFace(plane, u - reach, u + reach, v - reach, v + reach).Face();
    }
    case GeomAbs_Cylinder: {
        const gp_Cylinder c = s.Cylinder();
        double u = 0.0, v = 0.0;
        ElSLib::Parameters(c, centre, u, v);
        return BRepBuilderAPI_MakeFace(c, 0.0, turn, v - reach, v + reach).Face();
    }
    case GeomAbs_Cone: {
        const gp_Cone c = s.Cone();
        double u = 0.0, v = 0.0;
        ElSLib::Parameters(c, centre, u, v);
        // Up to the apex (where the radius is zero) on that side, not through it.
        const double apex = -c.RefRadius() / std::sin(c.SemiAngle());
        const double gap = 1e-6 * std::max(1.0, reach);
        const double v0 = apex < v ? std::max(v - reach, apex + gap) : v - reach;
        const double v1 = apex < v ? v + reach : std::min(v + reach, apex - gap);
        return BRepBuilderAPI_MakeFace(c, 0.0, turn, v0, v1).Face();
    }
    case GeomAbs_Sphere: return BRepBuilderAPI_MakeFace(s.Sphere()).Face();
    case GeomAbs_Torus: return BRepBuilderAPI_MakeFace(s.Torus()).Face();
    default: return face;
    }
}

NamedShape trimByFace(const NamedShape& prism, const TopoDS_Face& surface, const std::string& feature,
                      std::string* error) {
    const std::vector<TopoDS_Face> starts = prism.find(feature + "/StartCap");
    const std::vector<TopoDS_Face> ends = prism.find(feature + "/EndCap");
    if (starts.empty() || ends.empty() || surface.IsNull()) {
        fail(error, "nothing to trim");
        return {};
    }
    try {
        Bnd_Box box;
        BRepBndLib::Add(prism.shape, box);
        BRepBndLib::Add(surface, box);
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        const gp_Pnt centre(0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1));
        const double reach = 2.0 * std::sqrt(box.SquareExtent()) + 1.0;
        const TopoDS_Face cutter = extendedFace(surface, centre, reach);

        BRepAlgoAPI_Splitter op;
        NCollection_List<TopoDS_Shape> arguments, tools;
        arguments.Append(prism.shape);
        tools.Append(cutter);
        op.SetArguments(arguments);
        op.SetTools(tools);
        Handle(Watch) watch = new Watch();
        op.Build(watch->Start());
        if (!op.IsDone() || op.HasErrors()) {
            fail(error, watch->stopped() ? kStopped : kNoReason);
            return {};
        }
        // The caps as they are after the split (whole, or in pieces).
        const auto piecesOf = [&op](const std::vector<TopoDS_Face>& faces) {
            NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> out;
            for (const TopoDS_Face& f : faces) {
                const auto& modified = op.Modified(f);
                if (modified.IsEmpty()) {
                    out.Add(f);
                }
                for (auto it = modified.cbegin(); it != modified.cend(); ++it) {
                    out.Add(*it);
                }
            }
            return out;
        };
        const auto startPieces = piecesOf(starts);
        const auto endPieces = piecesOf(ends);
        BRep_Builder builder;
        TopoDS_Compound kept;
        builder.MakeCompound(kept);
        int count = 0;
        for (TopExp_Explorer solid(op.Shape(), TopAbs_SOLID); solid.More(); solid.Next()) {
            bool atStart = false, atEnd = false;
            for (TopExp_Explorer f(solid.Current(), TopAbs_FACE); f.More(); f.Next()) {
                atStart = atStart || startPieces.Contains(f.Current());
                atEnd = atEnd || endPieces.Contains(f.Current());
            }
            if (atStart && atEnd) {
                fail(error, "the surface does not reach right across the profile");
                return {};
            }
            if (atStart) {
                builder.Add(kept, solid.Current());
                ++count;
            }
        }
        if (count == 0) {
            fail(error, "the surface does not meet it");
            return {};
        }
        NamedShape r;
        r.shape = singleSolidOrSelf(kept);
        carryNames(op, prism, r);
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
        TopExp::MapShapes(r.shape, TopAbs_FACE, inResult);
        const auto& made = op.Modified(cutter);
        for (auto it = made.cbegin(); it != made.cend(); ++it) {
            if (const int i = inResult.FindIndex(*it); i > 0 && r.namesOf(inResult(i)).empty()) {
                r.add(TopoDS::Face(inResult(i)), feature + "/EndCap");
            }
        }
        if (!isValid(r.shape)) {
            fail(error, "the trimmed solid is not valid");
            return {};
        }
        return r;
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

std::vector<TopoDS_Edge> sketchEdges(const sketch::Sketch& s, const gp_Ax3& plane) {
    const PlaneMap map(plane);
    std::vector<TopoDS_Edge> edges;
    for (const Curve& c : s.curves()) {
        if (c.construction) {
            continue;
        }
        TopoDS_Edge edge;
        if (c.type == CurveType::Line) {
            const sketch::Point* a = s.point(c.p1);
            const sketch::Point* b = s.point(c.p2);
            if (!a || !b || std::hypot(b->x - a->x, b->y - a->y) < 1e-9) {
                continue;
            }
            edge = BRepBuilderAPI_MakeEdge(map.at(P2{a->x, a->y}), map.at(P2{b->x, b->y})).Edge();
        } else if (const Handle(Geom_Ellipse) ellipse = c.type == CurveType::Ellipse ? ellipseOf(s, c, map, true) : Handle(Geom_Ellipse)();
                   !ellipse.IsNull()) {
            const sketch::Point *a = s.point(c.p1), *b = s.point(c.p2);
            const TopoDS_Vertex start = BRepBuilderAPI_MakeVertex(a ? map.at(P2{a->x, a->y}) : ellipse->Value(0));
            edge = ellipseEdge(ellipse, start, a && b ? BRepBuilderAPI_MakeVertex(map.at(P2{b->x, b->y})).Vertex() : start);
            if (edge.IsNull()) {
                continue;
            }
        } else if (isFreeform(c)) {
            const auto b = sketch::splineOf(s, c);
            const sketch::BSpline whole = sketch::segment(*b, b->first(), b->last()); // clamped
            edge = BRepBuilderAPI_MakeEdge(curveOf(whole, map), whole.first(), whole.last()).Edge();
        } else {
            const gp_Pnt center = map.at(sketch::centerOf(s, c));
            const double r = sketch::radiusOf(s, c);
            if (r < 1e-9) {
                continue;
            }
            const Handle(Geom_Circle) circle = new Geom_Circle(gp_Ax2(center, map.normal(), map.xDir()), r);
            if (c.type == CurveType::Circle) {
                edge = BRepBuilderAPI_MakeEdge(circle).Edge();
            } else {
                const sketch::Point* a = s.point(c.p1);
                const sketch::Point* b = s.point(c.p2);
                if (!a || !b) {
                    continue;
                }
                const gp_Circ g = circle->Circ();
                const double u1 = ElCLib::Parameter(g, map.at(P2{a->x, a->y}));
                double u2 = ElCLib::Parameter(g, map.at(P2{b->x, b->y}));
                while (u2 <= u1 + 1e-12) {
                    u2 += kTwoPi;
                }
                edge = BRepBuilderAPI_MakeEdge(circle, u1, u2).Edge();
            }
        }
        edges.push_back(edge);
    }
    return edges;
}

TopoDS_Wire pathWire(const sketch::Sketch& s, const gp_Ax3& plane, std::string* error) {
    try {
        return pathWire(sketchEdges(s, plane), error);
    } catch (const Standard_Failure& e) {
        fail(error, std::string("the path could not be made: ") + e.what());
        return {};
    }
}

TopoDS_Wire pathWire(const std::vector<TopoDS_Edge>& edges, std::string* error) {
    try {
        if (edges.empty()) {
            fail(error, "choose a path with at least one curve or edge");
            return {};
        }
        NCollection_List<TopoDS_Shape> chain;
        for (const auto& edge : edges) {
            chain.Append(edge);
        }
        BRepBuilderAPI_MakeWire wire;
        wire.Add(chain);
        if (!wire.IsDone()) {
            fail(error, "the curves or edges do not join into one chain");
            return {};
        }
        size_t inWire = 0;
        for (TopExp_Explorer it(wire.Wire(), TopAbs_EDGE); it.More(); it.Next()) {
            ++inWire;
        }
        if (inWire != edges.size()) {
            fail(error, "the path does not join into one chain (there is a gap)");
            return {};
        }
        // A chain: no point where three or more of them meet.
        NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> ends;
        TopExp::MapShapesAndAncestors(wire.Wire(), TopAbs_VERTEX, TopAbs_EDGE, ends);
        for (int i = 1; i <= ends.Extent(); ++i) {
            if (ends(i).Extent() > 2) {
                fail(error, "the path branches where three or more edges meet");
                return {};
            }
        }
        return wire.Wire();
    } catch (const Standard_Failure& e) {
        fail(error, std::string("the path could not be made: ") + e.what());
        return {};
    }
}

namespace {

// Names a swept or lofted solid's faces from the operation's history: sides after the profile
// edges they come from, the two ends as caps; anything left "<feature>/Face<n>".
template <class Op>
NamedShape nameSwept(Op& op, const std::vector<std::pair<TopoDS_Edge, sketch::Id>>& edges, const std::string& feature,
                     const std::string& sketchKey) {
    NamedShape part;
    part.shape = op.Shape();
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
    TopExp::MapShapes(part.shape, TopAbs_FACE, inResult);
    const auto name = [&](const TopoDS_Shape& made, const std::string& text) {
        if (const int k = made.IsNull() ? 0 : inResult.FindIndex(made); k > 0 && part.namesOf(inResult(k)).empty()) {
            part.add(TopoDS::Face(inResult(k)), text);
        }
    };
    for (const auto& [edge, curve] : edges) {
        for (const TopoDS_Shape& made : op.Generated(edge)) {
            name(made, feature + "/Side(" + sketchKey + ":" + std::to_string(curve) + ")");
        }
    }
    name(op.FirstShape(), feature + "/StartCap");
    name(op.LastShape(), feature + "/EndCap");
    int unnamed = 0;
    for (int k = 1; k <= inResult.Extent(); ++k) {
        if (part.namesOf(inResult(k)).empty()) {
            part.add(TopoDS::Face(inResult(k)), feature + "/Face" + std::to_string(++unnamed));
        }
    }
    orientAsInShape(part);
    return part;
}

// One profile face swept along `path` as a pipe shell set up by `setUp`: the solid of its outer loop less
// those of its islands.
NamedShape sweepLoops(const TopoDS_Face& face, const std::vector<std::pair<TopoDS_Edge, sketch::Id>>& edges,
                      const std::string& feature, const std::string& sketchKey, std::string* error,
                      const TopoDS_Wire& path, const std::function<void(BRepOffsetAPI_MakePipeShell&)>& setUp) {
    const auto one = [&](const TopoDS_Wire& wire) {
        BRepOffsetAPI_MakePipeShell op(path);
        setUp(op);
        op.Add(wire, false, false);
        Handle(Watch) watch = new Watch();
        op.Build(watch->Start());
        if (!op.IsDone() || !op.MakeSolid()) {
            fail(error, watch->stopped() ? kStopped : kNoReason);
            return NamedShape{};
        }
        NamedShape part = nameSwept(op, edges, feature, sketchKey);
        GProp_GProps props;
        BRepGProp::VolumeProperties(part.shape, props);
        if (props.Mass() < 0.0) { // an island's loop runs the other way round
            part.shape.Reverse();
            orientAsInShape(part);
        }
        return part;
    };
    const TopoDS_Wire outer = BRepTools::OuterWire(face);
    NamedShape result = one(outer);
    for (TopExp_Explorer it(face, TopAbs_WIRE); it.More() && !result.isNull(); it.Next()) {
        if (it.Current().IsSame(outer)) {
            continue;
        }
        const NamedShape island = one(TopoDS::Wire(it.Current()));
        result = island.isNull() ? NamedShape{} : cut(result, island, error);
    }
    return result;
}

// The direction the path sets off in; nothing for a path without edges.
std::optional<gp_Dir> startDirection(const TopoDS_Wire& path) {
    BRepTools_WireExplorer it(path);
    if (!it.More()) {
        return std::nullopt;
    }
    const BRepAdaptor_Curve curve(it.Current());
    const bool reversed = it.Current().Orientation() == TopAbs_REVERSED;
    gp_Pnt at;
    gp_Vec along;
    curve.D1(reversed ? curve.LastParameter() : curve.FirstParameter(), at, along);
    if (along.Magnitude() < gp::Resolution()) {
        return std::nullopt;
    }
    return gp_Dir(reversed ? -along : along);
}

} // namespace

// The radius of the tightest bend of a path; infinite when it is straight.
static double tightestBend(const TopoDS_Wire& path) {
    double most = 0.0; // curvature
    for (TopExp_Explorer it(path, TopAbs_EDGE); it.More(); it.Next()) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(it.Current()));
        if (curve.GetType() == GeomAbs_Line) {
            continue;
        }
        const int pieces = curve.GetType() == GeomAbs_Circle ? 1 : 24 * std::max(1, curve.NbIntervals(GeomAbs_C2));
        for (int i = 0; i <= pieces; ++i) {
            gp_Pnt p;
            gp_Vec d1, d2;
            curve.D2(curve.FirstParameter() + (curve.LastParameter() - curve.FirstParameter()) * i / pieces, p, d1, d2);
            if (const double speed = d1.Magnitude(); speed > 1e-12) {
                most = std::max(most, d1.Crossed(d2).Magnitude() / (speed * speed * speed));
            }
        }
    }
    return most > 0.0 ? 1.0 / most : std::numeric_limits<double>::infinity();
}

NamedShape roundSweep(const TopoDS_Wire& path, double radius, const std::string& feature,
                      const std::string& side, std::string* error, bool helix) {
    const auto along = startDirection(path);
    if (!along) {
        fail(error, "the path needs a start direction");
        return {};
    }
    // Round a tighter bend than its own radius it would fold into itself on the inside.
    if (const double bend = tightestBend(path); radius >= bend) {
        char text[160];
        std::snprintf(text, sizeof text, "The path bends too tightly: its smallest radius is %.4g mm, and the pipe's %.4g mm. "
                      "Use a smaller diameter or a gentler path.", bend, radius);
        fail(error, text);
        return {};
    }
    const gp_Pnt start = BRep_Tool::Pnt(BRepTools_WireExplorer(path).CurrentVertex());
    const gp_Circ circle(gp_Ax2(start, *along), radius);
    const TopoDS_Edge rim = BRepBuilderAPI_MakeEdge(circle);
    BRepOffsetAPI_MakePipeShell op(path);
    if (helix) {
        op.SetMode(true); // the Frenet frame follows the helix continuously
    } else {
        op.SetTransitionMode(BRepBuilderAPI_RightCorner);
    }
    op.Add(BRepBuilderAPI_MakeWire(rim).Wire());
    Handle(Watch) watch = new Watch(8.0);
    op.Build(watch->Start());
    if (watch->ranOut()) {
        fail(error, "The sweep took too long. Try a shorter path or fewer turns.");
        return {};
    }
    if (!op.IsDone() || !op.MakeSolid() || !isValid(op.Shape())) {
        fail(error, watch->stopped() ? kStopped : "The sweep failed. Try a smaller diameter or a gentler bend.");
        return {};
    }
    // A wire can be a single chain and still cross itself. The topology check alone misses
    // intersections between distant stretches of pipe.
    if (!helix) {
        BRepAlgoAPI_Check check(op.Shape(), false, true, watch->Start());
        if (watch->ranOut() || watch->stopped()) {
            fail(error, watch->stopped() ? kStopped : "Checking the pipe took too long. Try a simpler path.");
            return {};
        }
        if (!check.IsValid()) {
            fail(error, "The pipe crosses itself. Check the path and diameter.");
            return {};
        }
    }
    NamedShape result;
    result.shape = op.Shape();
    // Each stretch of wall belongs to the segment that swept it. The order along the
    // path stays the same when the diameter changes, even if the face order changes.
    int segment = 0;
    for (BRepTools_WireExplorer it(path); it.More();) {
        const TopoDS_Edge edge = it.Current();
        it.Next();
        ++segment;
        // The last rim of a spring keeps its two face names when more turns are added.
        const auto suffix = helix && !it.More() ? "End" : "(" + std::to_string(segment) + ")";
        for (const auto& made : op.Generated(edge)) {
            if (made.ShapeType() == TopAbs_FACE) {
                result.add(TopoDS::Face(made), feature + "/" + side + suffix);
            }
        }
    }
    for (TopExp_Explorer it(result.shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face face = TopoDS::Face(it.Current());
        if (result.namesOf(face).empty()) {
            const char* cap = face.IsSame(op.FirstShape()) ? "StartCap" : face.IsSame(op.LastShape()) ? "EndCap" : nullptr;
            result.add(face, feature + "/" + (cap ? cap : side));
        }
    }
    orientAsInShape(result);
    return result;
}

namespace {

// One profile face swept along a path with corners, mitred there, or along a helix, where the frame of
// the curve itself keeps the profile square to the axis: the solid of its outer loop less its islands.
NamedShape sweepShell(const TopoDS_Face& face, const TopoDS_Wire& path, bool helix,
                      const std::vector<std::pair<TopoDS_Edge, sketch::Id>>& edges, const std::string& feature,
                      const std::string& sketchKey, std::string* error) {
    return sweepLoops(face, edges, feature, sketchKey, error, path, [helix](BRepOffsetAPI_MakePipeShell& op) {
        if (helix) {
            op.SetMode(true);
        } else {
            op.SetTransitionMode(BRepBuilderAPI_RightCorner);
        }
    });
}

} // namespace

NamedShape sweep(const Profile& profile, const TopoDS_Wire& path, const std::string& feature,
                 const std::string& sketchKey, std::string* error, bool keepNormal) {
    if (profile.empty()) {
        fail(error, "nothing to sweep");
        return {};
    }
    if (path.IsNull()) {
        fail(error, "there is no path");
        return {};
    }
    NamedShape result;
    for (const TopoDS_Face& face : profile.faces) {
        try {
            // A profile in a plane the path runs along would be pushed along itself: no solid, and
            // the modelling library can take very long to find that out.
            const BRepAdaptor_Surface surface(face);
            std::optional<gp_Dir> along = startDirection(path);
            if (surface.GetType() == GeomAbs_Plane) {
                // The profile can be at either end of the path.
                gp_Pnt last;
                std::optional<gp_Dir> arriving;
                for (BRepTools_WireExplorer it(path); it.More(); it.Next()) {
                    const BRepAdaptor_Curve curve(it.Current());
                    gp_Vec way;
                    curve.D1(it.Current().Orientation() == TopAbs_REVERSED ? curve.FirstParameter() : curve.LastParameter(), last, way);
                    arriving = way.Magnitude() < gp::Resolution() ? std::optional<gp_Dir>() : gp_Dir(way);
                }
                const gp_Pnt first = BRep_Tool::Pnt(BRepTools_WireExplorer(path).CurrentVertex());
                if (arriving && surface.Plane().Distance(first) > 1e-6 && surface.Plane().Distance(last) < 1e-6) {
                    along = arriving;
                }
            }
            if (surface.GetType() == GeomAbs_Plane && along &&
                std::abs(surface.Plane().Axis().Direction().Dot(*along)) < 0.01) {
                fail(error, "the profile lies along the path: sketch it on a plane the path goes through");
                return {};
            }
            NamedShape part;
            if (keepNormal) {
                // A fixed frame: the profile does not turn with the path.
                part = sweepLoops(face, profile.edges, feature, sketchKey, error, path,
                                  [frame = surface.Plane().Position().Ax2()](BRepOffsetAPI_MakePipeShell& op) { op.SetMode(frame); });
                if (part.isNull()) {
                    return {};
                }
            } else if (const bool corner = hasCorner(path); corner || isHelix(path)) {
                part = sweepShell(face, path, !corner, profile.edges, feature, sketchKey, error);
                if (part.isNull()) {
                    return {};
                }
            } else {
                BRepOffsetAPI_MakePipe pipe(path, face);
                Handle(Watch) watch = new Watch();
                pipe.Build(watch->Start());
                if (!pipe.IsDone()) {
                    fail(error, watch->stopped() ? kStopped : kNoReason);
                    return {};
                }
                part = nameSwept(pipe, profile.edges, feature, sketchKey);
            }
            if (!hasSolid(part.shape) || !isValid(part.shape)) {
                fail(error, "the swept body is not valid (does the path turn tighter than the profile is wide?)");
                return {};
            }
            if (overlapsItself(part.shape)) {
                fail(error, "the swept body would run through itself (does the path cross itself, or turn tighter than "
                            "the profile is wide?)");
                return {};
            }
            if (result.isNull()) {
                result = std::move(part);
                continue;
            }
            result = fuse(result, part, error);
            if (result.isNull()) {
                return {};
            }
        } catch (const Standard_Failure& e) {
            fail(error, thrown(e));
            return {};
        }
    }
    return result;
}

constexpr double kRailGap = 0.01; // mm from a rail a loft may be

NamedShape loft(const std::vector<LoftSection>& sections, bool ruled, const std::string& feature, std::string* error,
                const std::vector<TopoDS_Wire>& rails) {
    if (sections.size() < 2) {
        fail(error, "a loft needs at least two profiles");
        return {};
    }
    for (const LoftSection& s : sections) {
        if (s.profile.faces.size() != 1) {
            fail(error, "each profile must be one closed contour");
            return {};
        }
        if (s.profile.faces.front().IsNull() || BRepTools::OuterWire(s.profile.faces.front()).IsNull()) {
            fail(error, "a profile has no outline");
            return {};
        }
        int wires = 0;
        for (TopExp_Explorer it(s.profile.faces.front(), TopAbs_WIRE); it.More(); it.Next()) {
            ++wires;
        }
        if (wires != 1) {
            fail(error, "a loft profile cannot have holes in it");
            return {};
        }
    }
    // Profiles next to each other in one plane enclose nothing between them.
    for (std::size_t i = 1; i < sections.size(); ++i) {
        const BRepAdaptor_Surface a(sections[i - 1].profile.faces.front());
        const BRepAdaptor_Surface b(sections[i].profile.faces.front());
        if (a.GetType() == GeomAbs_Plane && b.GetType() == GeomAbs_Plane &&
            a.Plane().Axis().IsParallel(b.Plane().Axis(), 1e-9) && a.Plane().Distance(b.Plane().Location()) < 1e-6) {
            fail(error, "two profiles lie in one plane: a loft goes between profiles apart from each other");
            return {};
        }
    }
    if (ruled && !rails.empty()) {
        fail(error, "flat sides cannot follow rails");
        return {};
    }
    try {
        std::vector<TopoDS_Wire> wires;
        for (const LoftSection& s : sections) {
            wires.push_back(BRepTools::OuterWire(s.profile.faces.front()));
        }
        std::vector<std::pair<TopoDS_Edge, sketch::Id>> edges = sections.front().profile.edges;
        NamedShape part;
        for (int steps = 8;; steps *= 2) {
            const std::vector<TopoDS_Wire> through = rails.empty() ? wires : sectionsAlong(wires, rails, steps, error);
            if (through.empty()) {
                return {};
            }
            BRepOffsetAPI_ThruSections op(true, ruled, 1e-6);
            op.CheckCompatibility(rails.empty());
            for (const TopoDS_Wire& w : through) {
                op.AddWire(w);
            }
            Handle(Watch) watch = new Watch();
            op.Build(watch->Start());
            if (!op.IsDone()) {
                fail(error, watch->stopped() ? kStopped : kNoReason);
                return {};
            }
            if (!rails.empty()) {
                // Matching the profiles to each other may have cut or copied the first one's edges.
                std::vector<TopoDS_Edge> own;
                for (const auto& [edge, curve] : sections.front().profile.edges) {
                    own.push_back(edge);
                }
                edges.clear();
                const std::vector<int> from = liesOn(through.front(), own);
                std::size_t k = 0;
                for (BRepTools_WireExplorer it(through.front()); it.More(); it.Next(), ++k) {
                    if (k < from.size() && from[k] >= 0) {
                        edges.emplace_back(it.Current(), sections.front().profile.edges[static_cast<std::size_t>(from[k])].second);
                    }
                }
            }
            part = nameSwept(op, edges, feature, sections.front().sketchKey);
            if (rails.empty()) {
                break;
            }
            const double gap = railGap(part.shape, wires, rails);
            if (gap <= kRailGap) {
                break;
            }
            if (steps >= 32) {
                fail(error, "the sides cannot follow the rails, whose bends are too tight for them");
                return {};
            }
        }
        if (!hasSolid(part.shape) || !isValid(part.shape)) {
            fail(error, "the lofted body is not valid (do the profiles cross or twist?)");
            return {};
        }
        if (overlapsItself(part.shape)) {
            fail(error, "the lofted body folds back through itself (are the profiles in order?)");
            return {};
        }
        return part;
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

NamedShape holeSolid(const gp_Ax1& axis, const HoleShape& h, const std::string& prefix, std::string* error) {
    using Kind = HoleShape::Kind;
    const double r = 0.5 * h.diameter;
    const double depth = h.depth;
    if (!(r > 1e-6) || !(depth > 1e-6)) {
        fail(error, "the hole needs a diameter and a depth");
        return {};
    }
    // A hole 1e300 deep lost its depth to rounding: a flat disc, which cut the whole body away.
    const double widest = h.kind == Kind::Counterbore   ? std::max(h.counterboreDiameter, h.counterboreDepth)
                          : h.kind == Kind::Countersink ? h.countersinkDiameter
                                                        : 0.0;
    if (!(std::max({h.diameter, depth, widest}) <= kModelLimit)) {
        fail(error, "the hole is larger than the largest model (1 km)");
        return {};
    }
    if (h.tipAngle < 0.0 || h.tipAngle >= 180.0) {
        fail(error, "the drill point angle must be less than 180 degrees");
        return {};
    }
    // The profile in the half plane (radius, depth down the axis), corner by corner, each with the
    // name of the face the edge from the previous corner sweeps.
    std::vector<std::pair<std::pair<double, double>, std::string>> corners;
    corners.push_back({{0.0, 0.0}, ""});
    if (h.kind == Kind::Counterbore) {
        const double rc = 0.5 * h.counterboreDiameter;
        if (rc <= r + 1e-6) {
            fail(error, "the counterbore must be wider than the hole");
            return {};
        }
        if (!(h.counterboreDepth > 1e-6) || h.counterboreDepth >= depth - 1e-6) {
            fail(error, "the counterbore must be less deep than the hole");
            return {};
        }
        corners.push_back({{rc, 0.0}, "Top"});
        corners.push_back({{rc, h.counterboreDepth}, "Counterbore"});
        corners.push_back({{r, h.counterboreDepth}, "CounterboreFloor"});
    } else if (h.kind == Kind::Countersink) {
        const double rs = 0.5 * h.countersinkDiameter;
        if (rs <= r + 1e-6) {
            fail(error, "the countersink must be wider than the hole");
            return {};
        }
        if (!(h.countersinkAngle > 1.0) || h.countersinkAngle >= 179.0) {
            fail(error, "the countersink angle must be between 1 and 179 degrees");
            return {};
        }
        const double sink = (rs - r) / std::tan(0.5 * h.countersinkAngle * std::numbers::pi / 180.0);
        if (sink >= depth - 1e-6) {
            fail(error, "the countersink must be less deep than the hole");
            return {};
        }
        corners.push_back({{rs, 0.0}, "Top"});
        corners.push_back({{r, sink}, "Countersink"});
    } else {
        corners.push_back({{r, 0.0}, "Top"});
    }
    corners.push_back({{r, depth}, "Wall"});
    if (h.tipAngle > 1e-6) {
        corners.push_back({{0.0, depth + r / std::tan(0.5 * h.tipAngle * std::numbers::pi / 180.0)}, "Tip"});
    } else {
        corners.push_back({{0.0, depth}, "Bottom"});
    }
    try {
        const gp_Ax3 frame(axis.Location(), axis.Direction());
        const auto at = [&frame](double radius, double down) {
            return frame.Location()
                .Translated(gp_Vec(frame.XDirection()) * radius)
                .Translated(gp_Vec(frame.Direction()) * down);
        };
        BRepBuilderAPI_MakePolygon polygon;
        for (const auto& [corner, name] : corners) {
            polygon.Add(at(corner.first, corner.second));
        }
        polygon.Close();
        if (!polygon.IsDone()) {
            fail(error, "the hole profile could not be made");
            return {};
        }
        const TopoDS_Wire wire = polygon.Wire();
        BRepBuilderAPI_MakeFace face(wire, true);
        if (!face.IsDone()) {
            fail(error, "the hole profile could not be made");
            return {};
        }
        BRepPrimAPI_MakeRevol op(face.Face(), gp_Ax1(axis.Location(), axis.Direction()), 2.0 * std::numbers::pi);
        if (!op.IsDone()) {
            fail(error, "the hole could not be made");
            return {};
        }
        NamedShape r0;
        r0.shape = op.Shape();
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
        TopExp::MapShapes(r0.shape, TopAbs_FACE, inResult);
        // Each face is named by what it is and how deep it sits (a sweep's history leaves out the
        // flat faces of a full turn).
        const double floor = h.kind == Kind::Counterbore ? h.counterboreDepth : -1.0;
        int unnamed = 0;
        for (int k = 1; k <= inResult.Extent(); ++k) {
            const TopoDS_Face f = TopoDS::Face(inResult(k));
            BRepAdaptor_Surface surface(f);
            double u0, u1, v0, v1;
            BRepTools::UVBounds(f, u0, u1, v0, v1);
            const double down =
                gp_Vec(axis.Location(), surface.Value(0.5 * (u0 + u1), 0.5 * (v0 + v1))).Dot(gp_Vec(axis.Direction()));
            const double tol = 1e-6 * std::max(1.0, depth);
            std::string name;
            switch (surface.GetType()) {
            case GeomAbs_Plane:
                name = std::abs(down) < tol ? "Top" : std::abs(down - floor) < tol ? "CounterboreFloor" : "Bottom";
                break;
            case GeomAbs_Cylinder:
                name = h.kind == Kind::Counterbore && surface.Cylinder().Radius() > r + tol ? "Counterbore" : "Wall";
                break;
            case GeomAbs_Cone: name = down < depth ? "Countersink" : "Tip"; break;
            default: name = "Face" + std::to_string(++unnamed); break;
            }
            r0.add(f, prefix + "/" + name);
        }
        orientAsInShape(r0);
        if (!hasSolid(r0.shape) || !isValid(r0.shape)) {
            fail(error, "the hole is not a valid solid");
            return {};
        }
        return r0;
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

NamedShape transformed(const NamedShape& shape, const gp_Trsf& trsf,
                       const std::function<std::string(const std::string&)>& rename, std::string* error) {
    try {
        // Rigid motions only move the shape; a mirror needs its own geometry.
        BRepBuilderAPI_Transform op(shape.shape, trsf, trsf.IsNegative());
        if (!op.IsDone()) {
            fail(error, "the shape could not be moved");
            return {};
        }
        NamedShape r;
        r.shape = op.Shape();
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
        TopExp::MapShapes(r.shape, TopAbs_FACE, inResult);
        for (const auto& [face, name] : shape.faces) {
            const TopoDS_Shape image = op.ModifiedShape(face);
            if (const int i = image.IsNull() ? 0 : inResult.FindIndex(image); i > 0) {
                r.add(TopoDS::Face(inResult(i)), rename(name));
            }
        }
        int unnamed = 0;
        for (int i = 1; i <= inResult.Extent(); ++i) {
            if (r.namesOf(inResult(i)).empty()) {
                r.add(TopoDS::Face(inResult(i)), rename("Face" + std::to_string(++unnamed)));
            }
        }
        return r;
    } catch (const Standard_Failure& e) {
        fail(error, std::string("the shape could not be moved: ") + e.what());
        return {};
    }
}

NamedShape mirrored(const NamedShape& body, const gp_Ax2& plane, const std::string& feature, std::string* error) {
    gp_Trsf mirror;
    mirror.SetMirror(plane);
    NamedShape r = transformed(body, mirror, [&](const std::string& name) { return feature + "/Mirror(" + name + ")"; },
                               error);
    if (r.isNull()) {
        return r;
    }
    if (!hasSolid(r.shape) || !isValid(r.shape)) {
        fail(error, "the mirror image is not a valid body");
        return {};
    }
    return r;
}

TopoDS_Shape facesNamed(const NamedShape& shape, const std::string& prefix) {
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    std::vector<TopoDS_Face> added;
    for (const auto& [face, name] : shape.faces) {
        if (name.rfind(prefix, 0) == 0 &&
            std::none_of(added.begin(), added.end(), [&](const TopoDS_Face& f) { return f.IsSame(face); })) {
            builder.Add(compound, face);
            added.push_back(face);
        }
    }
    return compound;
}

namespace {

// Runs a boolean of `a` with `b`, a compound's shapes going in as tools of their own: copies
// gathered in one compound may overlap each other (a pattern of holes closer than their size),
// which a boolean allows between its operands but not inside one of them.
void addOperands(const TopoDS_Shape& shape, NCollection_List<TopoDS_Shape>& out) {
    if (shape.ShapeType() != TopAbs_COMPOUND) {
        out.Append(shape);
        return;
    }
    for (TopoDS_Iterator it(shape); it.More(); it.Next()) {
        addOperands(it.Value(), out);
    }
}

// Runs the boolean; false, with why in `error`, if it did not work.
bool runBoolean(BRepAlgoAPI_BooleanOperation& op, const TopoDS_Shape& a, const TopoDS_Shape& b, std::string* error) {
    if (!withinModelLimit(a) || !withinModelLimit(b)) {
        fail(error, "the solids reach more than 1 km from the origin, beyond the largest model");
        return false;
    }
    NCollection_List<TopoDS_Shape> arguments, tools;
    arguments.Append(a);
    addOperands(b, tools);
    op.SetArguments(arguments);
    op.SetTools(tools);
    op.SetRunParallel(true);
    Handle(Watch) watch = new Watch();
    op.Build(watch->Start());
    if (!op.IsDone() || op.HasErrors()) {
        fail(error, watch->stopped() ? kStopped : kNoReason);
        return false;
    }
    return true;
}

} // namespace

bool withinModelLimit(const TopoDS_Shape& shape) {
    if (shape.IsNull()) {
        return true;
    }
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    if (box.IsVoid()) {
        return true;
    }
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    return std::max({-x0, -y0, -z0, x1, y1, z1}) <= kModelLimit;
}

namespace {

// The shape with every face that closes on itself (a cylinder, a sphere, a torus) cut in two.
NamedShape withoutSeams(const NamedShape& s) {
    ShapeUpgrade_ShapeDivideClosed divide(s.shape);
    divide.Perform();
    NamedShape r;
    r.shape = divide.Result();
    if (r.isNull()) {
        return s;
    }
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
    TopExp::MapShapes(r.shape, TopAbs_FACE, inResult);
    for (const auto& [face, name] : s.faces) {
        const TopoDS_Shape now = divide.GetContext()->Apply(face);
        for (TopExp_Explorer it(now, TopAbs_FACE); it.More(); it.Next()) {
            if (const int i = inResult.FindIndex(it.Current()); i > 0) {
                r.add(TopoDS::Face(inResult(i)), name);
            }
        }
    }
    return r;
}

// Putting two pieces of a cone back together, the library moves the outline of one along the surface by the
// distance along the axis, not along the slope. The outline then lies beside its edges, and to hide that
// their tolerance grows to millimetres. Moves such outlines where they belong.
void mendCones(const TopoDS_Shape& shape) {
    constexpr double kOff = 1e-4;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> mended;
    for (TopExp_Explorer faces(shape, TopAbs_FACE); faces.More(); faces.Next()) {
        const TopoDS_Face face = TopoDS::Face(faces.Current().Oriented(TopAbs_FORWARD));
        const BRepAdaptor_Surface surface(face, false);
        if (surface.GetType() != GeomAbs_Cone) {
            continue;
        }
        for (TopExp_Explorer edges(face, TopAbs_EDGE); edges.More(); edges.Next()) {
            const TopoDS_Edge edge = TopoDS::Edge(edges.Current().Oriented(TopAbs_FORWARD));
            if (BRep_Tool::Tolerance(edge) < kOff || BRep_Tool::Degenerated(edge) || BRep_Tool::IsClosed(edge, face)) {
                continue;
            }
            double first = 0.0, last = 0.0;
            const Handle(Geom2d_Curve) outline = BRep_Tool::CurveOnSurface(edge, face, first, last);
            if (outline.IsNull()) {
                continue;
            }
            const BRepAdaptor_Curve curve(edge);
            const auto farthest = [&](double by) {
                double most = 0.0;
                for (int i = 0; i <= 16; ++i) {
                    const double t = first + (last - first) * i / 16;
                    const gp_Pnt2d uv = outline->Value(t);
                    most = std::max(most, curve.Value(t).Distance(surface.Value(uv.X(), uv.Y() + by)));
                }
                return most;
            };
            double u = 0.0, v = 0.0;
            ElSLib::Parameters(surface.Cone(), curve.Value(first), u, v);
            const double by = v - outline->Value(first).Y();
            const double before = farthest(0.0), after = farthest(by);
            if (before < kOff || after > std::min(kOff, before / 100.0)) {
                continue;
            }
            const Handle(Geom2d_Curve) moved = Handle(Geom2d_Curve)::DownCast(outline->Copy());
            moved->Translate(gp_Vec2d(0.0, by));
            BRep_Builder().UpdateEdge(edge, moved, face, Precision::Confusion());
            mended.Add(edge);
        }
    }
    if (mended.IsEmpty()) {
        return;
    }
    // The tolerances they need now.
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> beside, ends;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, beside);
    TopExp::MapShapesAndAncestors(shape, TopAbs_VERTEX, TopAbs_EDGE, ends);
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> corners;
    for (int i = 1; i <= mended.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(mended(i));
        const BRepAdaptor_Curve curve(edge);
        double off = 0.0;
        if (const auto* faces = beside.Seek(edge)) {
            for (const TopoDS_Shape& other : *faces) {
                const TopoDS_Face face = TopoDS::Face(other.Oriented(TopAbs_FORWARD));
                double first = 0.0, last = 0.0;
                const Handle(Geom2d_Curve) outline = BRep_Tool::CurveOnSurface(edge, face, first, last);
                const BRepAdaptor_Surface surface(face, false);
                for (int k = 0; !outline.IsNull() && k <= 16; ++k) {
                    const double t = first + (last - first) * k / 16;
                    const gp_Pnt2d uv = outline->Value(t);
                    off = std::max(off, curve.Value(t).Distance(surface.Value(uv.X(), uv.Y())));
                }
            }
        }
        Handle(BRep_TEdge)::DownCast(edge.TShape())->Tolerance(std::max(1.1 * off, Precision::Confusion()));
        TopExp::MapShapes(edge, TopAbs_VERTEX, corners);
    }
    for (int i = 1; i <= corners.Extent(); ++i) {
        const TopoDS_Vertex& corner = TopoDS::Vertex(corners(i));
        const gp_Pnt at = BRep_Tool::Pnt(corner);
        double off = Precision::Confusion();
        if (const auto* edges = ends.Seek(corner)) {
            for (const TopoDS_Shape& other : *edges) {
                const TopoDS_Edge& edge = TopoDS::Edge(other);
                off = std::max(off, BRep_Tool::Tolerance(edge));
                if (!BRep_Tool::Degenerated(edge)) {
                    const BRepAdaptor_Curve curve(edge);
                    off = std::max(off, 1.1 * std::min(at.Distance(curve.Value(curve.FirstParameter())),
                                                       at.Distance(curve.Value(curve.LastParameter()))));
                }
            }
        }
        Handle(BRep_TVertex)::DownCast(corner.TShape())->Tolerance(off);
    }
}

// Runs the boolean on `a` and `b`, keeps the names of both and checks the body it made (`what`: "union", ...).
template <class Op>
NamedShape onceOver(const NamedShape& a, const NamedShape& b, std::string* error, bool simplify, const char* what) {
    Op op;
    if (!runBoolean(op, a.shape, b.shape, error)) {
        return {};
    }
    if (simplify) {
        op.SimplifyResult(true, true);
        mendCones(op.Shape());
    }
    NamedShape r;
    r.shape = singleSolidOrSelf(op.Shape());
    carryNames(op, a, r);
    carryNames(op, b, r);
    // What two bodies share, or what is left of one, can be nothing; both together cannot.
    if (!isValid(r.shape) || (std::is_same_v<Op, BRepAlgoAPI_Fuse> && !TopExp_Explorer(r.shape, TopAbs_FACE).More())) {
        fail(error, std::string("the ") + what + " made an invalid body");
        return {};
    }
    return r;
}

template <class Op>
NamedShape booleanOf(const NamedShape& a, const NamedShape& b, std::string* error, bool simplify, const char* what) {
    std::string why;
    NamedShape r;
    try {
        r = onceOver<Op>(a, b, &why, simplify, what);
    } catch (const Standard_Failure& failure) {
        why = failure.what(); // often from putting the pieces together, so go on
    }
    if (!r.isNull() || why == kStopped) {
        if (r.isNull()) {
            fail(error, why);
        }
        return r;
    }
    // Two things the library gets wrong where faces cross on the seam of one that closes on itself (spheres
    // side by side along X, a hole with its seam on the edge of a box): putting the pieces of a face back
    // together afterwards, and the boolean. So once more leaving the pieces, then without seams.
    const auto again = [&](const NamedShape& first, const NamedShape& second, bool joined) {
        try {
            std::string ignored;
            return onceOver<Op>(first, second, &ignored, joined, what);
        } catch (const Standard_Failure&) {
            return NamedShape(); // the first reason stands
        }
    };
    if (simplify) {
        r = again(a, b, false);
    }
    if (r.isNull()) {
        const NamedShape openA = withoutSeams(a), openB = withoutSeams(b);
        r = again(openA, openB, true);
        if (r.isNull()) {
            r = again(openA, openB, false);
        }
    }
    if (r.isNull()) {
        fail(error, why);
    }
    return r;
}

} // namespace

NamedShape fuse(const NamedShape& a, const NamedShape& b, std::string* error, bool simplify) {
    return booleanOf<BRepAlgoAPI_Fuse>(a, b, error, simplify, "union");
}

bool crowded(const std::vector<NamedShape>& shapes) {
    if (shapes.size() < 18) {
        return false; // n (n - 1) / 2 pairs: no more than 8 n overlaps
    }
    std::vector<Bnd_Box> boxes(shapes.size());
    for (size_t i = 0; i < shapes.size(); ++i) {
        BRepBndLib::Add(shapes[i].shape, boxes[i]);
    }
    size_t overlaps = 0;
    for (size_t i = 0; i < boxes.size(); ++i) {
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            if (!boxes[i].IsOut(boxes[j]) && ++overlaps > 8 * shapes.size()) {
                return true;
            }
        }
    }
    return false;
}

NamedShape fuseInPairs(std::vector<NamedShape> shapes, std::string* error) {
    if (shapes.empty()) {
        fail(error, "nothing to join");
        return {};
    }
    const OneOperation operation; // 90 copies take 2 s, each step well under the second it takes to stop
    while (shapes.size() > 1) {
        std::vector<NamedShape> next;
        for (size_t i = 0; i + 1 < shapes.size(); i += 2) {
            next.push_back(fuse(shapes[i], shapes[i + 1], error));
            if (next.back().isNull()) {
                return {};
            }
        }
        if (shapes.size() % 2 == 1) {
            next.push_back(std::move(shapes.back()));
        }
        shapes = std::move(next);
    }
    return std::move(shapes.front());
}

NamedShape joinedFaces(const NamedShape& body) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    TopExp::MapShapes(body.shape, TopAbs_FACE, faces);
    // Edges in a row, and pieces of balls and rings, are where it goes wrong: then without joining those.
    for (const auto& [flatOnly, edges] : {std::pair(false, true), std::pair(false, false), std::pair(true, true), std::pair(true, false)}) {
        try {
            ShapeUpgrade_UnifySameDomain unify(body.shape, edges, true, false);
            for (int i = 1; flatOnly && i <= faces.Extent(); ++i) {
                const GeomAbs_SurfaceType type = BRepAdaptor_Surface(TopoDS::Face(faces(i)), false).GetType();
                for (TopExp_Explorer it(faces(i), TopAbs_EDGE); type != GeomAbs_Plane && type != GeomAbs_Cylinder && it.More(); it.Next()) {
                    unify.KeepShape(it.Current());
                }
            }
            unify.Build();
            NamedShape r;
            r.shape = unify.Shape();
            if (r.shape.IsNull() || !isValid(r.shape)) {
                continue;
            }
            const Handle(BRepTools_History)& history = unify.History();
            for (const auto& [face, name] : body.faces) {
                const NCollection_List<TopoDS_Shape>& images = history->Modified(face);
                for (const TopoDS_Shape& image : images) {
                    if (image.ShapeType() == TopAbs_FACE) {
                        r.add(TopoDS::Face(image), name);
                    }
                }
                if (images.IsEmpty() && !history->IsRemoved(face)) {
                    r.add(face, name);
                }
            }
            return r;
        } catch (const Standard_Failure&) {
            // as it is
        }
    }
    return body;
}

NamedShape cut(const NamedShape& body, const NamedShape& tool, std::string* error, bool simplify) {
    return booleanOf<BRepAlgoAPI_Cut>(body, tool, error, simplify, "cut");
}

NamedShape common(const NamedShape& a, const NamedShape& b, std::string* error) {
    return booleanOf<BRepAlgoAPI_Common>(a, b, error, true, "intersection");
}

bool touches(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    Bnd_Box ba, bb;
    BRepBndLib::Add(a, ba);
    BRepBndLib::Add(b, bb);
    ba.Enlarge(1e-6);
    if (ba.IsOut(bb)) {
        return false;
    }
    // Only the faces near the other shape can: with threads on a body, all of them take seconds.
    using Boxed = std::vector<std::pair<TopoDS_Face, Bnd_Box>>;
    const auto facesNear = [](const TopoDS_Shape& shape, const Bnd_Box& other, int& count) {
        Boxed out;
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next(), ++count) {
            Bnd_Box box;
            BRepBndLib::Add(it.Current(), box);
            box.Enlarge(1e-6);
            if (!box.IsOut(other)) {
                out.emplace_back(TopoDS::Face(it.Current()), box);
            }
        }
        return out;
    };
    int countA = 0, countB = 0;
    const Boxed ofA = facesNear(a, bb, countA), ofB = facesNear(b, ba, countB);
    if (countA == 0 || countB == 0) { // wires and points
        BRepExtrema_DistShapeShape dist(a, b);
        return dist.IsDone() && dist.Value() < 1e-6;
    }
    // One in the other, or reaching into it: a corner of each piece, then places along its edges. Two that share
    // some space, as nearly all that are asked about do, are found out by this, and quickly.
    const auto reachesInto = [](const TopoDS_Shape& other, Inside& inside) {
        TopAbs_ShapeEnum kind = TopAbs_SOLID;
        while (kind != TopAbs_FACE && !TopExp_Explorer(other, kind).More()) {
            kind = kind == TopAbs_SOLID ? TopAbs_SHELL : TopAbs_FACE;
        }
        for (TopExp_Explorer piece(other, kind); piece.More(); piece.Next()) {
            const TopExp_Explorer corner(piece.Current(), TopAbs_VERTEX);
            if (corner.More() && inside.at(BRep_Tool::Pnt(TopoDS::Vertex(corner.Current()))) != TopAbs_OUT) {
                return true;
            }
        }
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
        TopExp::MapShapes(other, TopAbs_EDGE, edges);
        for (int i = 1; i <= std::min(edges.Extent(), 24); ++i) {
            const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
            if (BRep_Tool::Degenerated(edge)) {
                continue;
            }
            const BRepAdaptor_Curve curve(edge);
            const double from = curve.FirstParameter(), to = curve.LastParameter();
            for (const double at : {0.5, 0.23, 0.77}) {
                if (inside.at(curve.Value(from + at * (to - from))) != TopAbs_OUT) {
                    return true;
                }
            }
        }
        return false;
    };
    Inside inA(a), inB(b);
    if (reachesInto(b, inA) || reachesInto(a, inB)) {
        return true;
    }
    // Two that touch are enough, so the quickest pairs come first: a small face with a plane, then other plain
    // faces (cylinders, cones ...), then the rest.
    enum Speed { Flat, Plain, Free };
    struct Pair {
        const TopoDS_Face *a, *b;
        Speed speed;
        double size;
    };
    struct Kind {
        GeomAbs_SurfaceType type;
        gp_Cylinder cylinder;
    };
    const auto kindsOf = [](const Boxed& faces) {
        std::vector<Kind> out;
        for (const auto& [face, box] : faces) {
            const BRepAdaptor_Surface surface(face, false);
            out.push_back({surface.GetType(), surface.GetType() == GeomAbs_Cylinder ? surface.Cylinder() : gp_Cylinder()});
        }
        return out;
    };
    // Cylinders side by side or one round the other: whole ones that do not meet have no parts that do.
    const auto apart = [](const gp_Cylinder& one, const gp_Cylinder& two) {
        if (!one.Axis().Direction().IsParallel(two.Axis().Direction(), 1e-12)) {
            return false;
        }
        const double between = gp_Lin(one.Axis()).Distance(two.Location());
        return between > one.Radius() + two.Radius() + 1e-5 || between < std::abs(one.Radius() - two.Radius()) - 1e-5;
    };
    std::vector<Pair> pairs;
    const std::vector<Kind> kindsA = kindsOf(ofA), kindsB = kindsOf(ofB);
    for (size_t i = 0; i < ofA.size(); ++i) {
        for (size_t j = 0; j < ofB.size(); ++j) {
            const GeomAbs_SurfaceType one = kindsA[i].type, two = kindsB[j].type;
            if (ofA[i].second.IsOut(ofB[j].second) ||
                (one == GeomAbs_Cylinder && two == GeomAbs_Cylinder && apart(kindsA[i].cylinder, kindsB[j].cylinder))) {
                continue;
            }
            const Speed speed = one >= GeomAbs_BezierSurface || two >= GeomAbs_BezierSurface ? Free
                                : one == GeomAbs_Plane || two == GeomAbs_Plane              ? Flat
                                                                                            : Plain;
            pairs.push_back({&ofA[i].first, &ofB[j].first, speed, ofA[i].second.SquareExtent() + ofB[j].second.SquareExtent()});
        }
    }
    std::ranges::stable_sort(pairs, [](const Pair& x, const Pair& y) { return std::pair(x.speed, x.size) < std::pair(y.speed, y.size); });
    const auto meet = [&pairs](Speed speed) {
        return std::ranges::any_of(pairs, [speed](const Pair& p) {
            if (p.speed != speed) {
                return false;
            }
            BRepExtrema_DistShapeShape dist(*p.a, *p.b);
            return dist.IsDone() && dist.Value() < 1e-6;
        });
    };
    return meet(Flat) || meet(Plain) || meet(Free);
}

double removedVolume(const TopoDS_Shape& before, const TopoDS_Shape& after, double* scale) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> was, is;
    TopExp::MapShapes(before, TopAbs_FACE, was);
    TopExp::MapShapes(after, TopAbs_FACE, is);
    std::vector<std::pair<TopoDS_Face, double>> changed;
    const auto collect = [&changed](const TopoDS_Shape& shape, const auto& others, double sign) {
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            if (!others.Contains(it.Current())) {
                changed.emplace_back(TopoDS::Face(it.Current()), sign);
            }
        }
    };
    collect(before, is, 1.0);
    collect(after, was, -1.0);
    // Measured from their middle, so that little is added up.
    Bnd_Box box;
    for (const auto& [face, sign] : changed) {
        BRepBndLib::Add(face, box);
    }
    double sum = 0.0, size = 0.0;
    if (!box.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        const gp_Pnt middle(0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1));
        for (const auto& [face, sign] : changed) {
            if ((face.Orientation() != TopAbs_FORWARD && face.Orientation() != TopAbs_REVERSED) || BRep_Tool::Surface(face).IsNull()) {
                continue;
            }
            // Not BRepGProp::VolumeProperties, which measures every face from a point of its own.
            BRepGProp_Face domain;
            domain.Load(face);
            BRepGProp_Vinert part;
            part.SetLocation(middle);
            if (face.NbChildren() == 0) {
                part.Perform(domain);
            } else {
                BRepGProp_Domain edges;
                edges.Init(face);
                part.Perform(domain, edges);
            }
            sum += sign * part.Mass();
            size += std::abs(part.Mass());
        }
    }
    if (scale) {
        *scale = size;
    }
    return sum;
}

bool hasSolid(const TopoDS_Shape& shape) {
    return !shape.IsNull() && TopExp_Explorer(shape, TopAbs_SOLID).More();
}

void setStopCheck(StopCheck check) { g_stopCheck = check; }

bool stopAsked(double seconds) {
    const StopCheck check = g_stopCheck.load();
    return check && check(seconds);
}

TimeLimit::TimeLimit(double seconds) : m_outer(t_limitEnd) {
    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    t_limitEnd = m_outer ? std::min(*m_outer, end) : end;
}
TimeLimit::~TimeLimit() { t_limitEnd = m_outer; }
bool TimeLimit::ranOut() const { return std::chrono::steady_clock::now() > *t_limitEnd; }

OperationClocks::OperationClocks() : m_start(t_operationStart), m_limitEnd(t_limitEnd) {}
void OperationClocks::restore() const {
    t_operationStart = m_start;
    t_limitEnd = m_limitEnd;
}

namespace {

// The edge two faces of a shape share, if they share exactly one.
std::optional<TopoDS_Edge> sharedEdge(const TopoDS_Face& a, const TopoDS_Face& b) {
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> edgesOfA;
    for (TopExp_Explorer e(a, TopAbs_EDGE); e.More(); e.Next()) {
        edgesOfA.Add(e.Current());
    }
    std::optional<TopoDS_Edge> found;
    for (TopExp_Explorer e(b, TopAbs_EDGE); e.More(); e.Next()) {
        if (edgesOfA.Contains(e.Current())) {
            if (found && !found->IsSame(e.Current())) {
                return std::nullopt;
            }
            found = TopoDS::Edge(e.Current());
        }
    }
    return found;
}

// The curved faces that offsetting the body by `distance` (negative: inwards) shrinks to nothing: a
// convex cylinder, sphere or torus tube (a round, a pin) no larger than the distance inwards, a
// concave one (a hole, a round inside a corner) outwards.
// OCCT's offset of the whole body can take minutes over such a face before it gives up.
std::vector<TopoDS_Face> collapsingRounds(const TopoDS_Shape& body, double distance) {
    std::vector<TopoDS_Face> found;
    for (TopExp_Explorer e(body, TopAbs_FACE); e.More(); e.Next()) {
        const TopoDS_Face& face = TopoDS::Face(e.Current());
        const BRepAdaptor_Surface surface(face);
        double radius = 0.0;
        gp_Pnt centre; // of the round at the point looked at
        double u0, u1, v0, v1;
        BRepTools::UVBounds(face, u0, u1, v0, v1);
        gp_Pnt p;
        gp_Vec du, dv;
        surface.D1((u0 + u1) / 2.0, (v0 + v1) / 2.0, p, du, dv);
        switch (surface.GetType()) {
        case GeomAbs_Cylinder: {
            const gp_Cylinder c = surface.Cylinder();
            radius = c.Radius();
            centre = ElCLib::Value(ElCLib::Parameter(gp_Lin(c.Axis()), p), gp_Lin(c.Axis()));
            break;
        }
        case GeomAbs_Sphere:
            radius = surface.Sphere().Radius();
            centre = surface.Sphere().Location();
            break;
        case GeomAbs_Torus: {
            const gp_Torus t = surface.Torus();
            radius = t.MinorRadius();
            // The centre of the tube: on the torus' middle circle, towards the point.
            const gp_Vec axis(t.Axis().Direction());
            gp_Vec out(t.Location(), p);
            out -= axis * out.Dot(axis);
            if (out.Magnitude() < 1e-12) {
                continue;
            }
            centre = t.Location().Translated(out.Normalized() * t.MajorRadius());
            break;
        }
        default:
            continue;
        }
        if (radius > std::abs(distance) * (1.0 + 1e-6) + 1e-7) {
            continue;
        }
        gp_Vec normal = du.Crossed(dv);
        if (normal.Magnitude() < 1e-12) {
            continue;
        }
        if (face.Orientation() == TopAbs_REVERSED) {
            normal.Reverse();
        }
        const bool convex = normal.Dot(gp_Vec(centre, p)) > 0.0;
        if (convex == (distance < 0.0)) {
            found.push_back(face);
        }
    }
    return found;
}

// The body without the rounds that the offset shrinks to nothing, its other faces grown together there.
// `ends`: with the faces that have nothing but such rounds about them, as the end of a pin has.
Smoothed withoutRounds(const NamedShape& body, const std::vector<TopoDS_Face>& openFaces, double distance, bool ends, bool& outOfTime) {
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> beside;
    TopExp::MapShapesAndAncestors(body.shape, TopAbs_EDGE, TopAbs_FACE, beside);
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces, gone;
    TopExp::MapShapes(body.shape, TopAbs_FACE, faces);
    for (const TopoDS_Face& face : collapsingRounds(body.shape, distance)) {
        gone.Add(face);
    }
    const int rounds = gone.Extent();
    for (bool more = ends; more;) {
        more = false;
        for (int i = 1; i <= faces.Extent(); ++i) {
            if (gone.Contains(faces(i))) {
                continue;
            }
            bool alone = true;
            for (TopExp_Explorer e(faces(i), TopAbs_EDGE); e.More() && alone; e.Next()) {
                for (const TopoDS_Shape& next : beside.FindFromKey(e.Current())) {
                    alone = alone && (next.IsSame(faces(i)) || gone.Contains(next));
                }
            }
            if (alone) {
                gone.Add(faces(i));
                more = true;
            }
        }
    }
    if (gone.Extent() >= faces.Extent() || (ends && gone.Extent() == rounds) ||
        std::any_of(openFaces.begin(), openFaces.end(), [&](const TopoDS_Face& f) { return gone.Contains(f); })) {
        return {};
    }
    try {
        BRepAlgoAPI_Defeaturing op;
        op.SetShape(body.shape);
        for (int i = 1; i <= gone.Extent(); ++i) {
            op.AddFaceToRemove(gone(i));
        }
        op.SetToFillHistory(true);
        Handle(Watch) watch = new Watch(kOffsetSeconds);
        op.Build(watch->Start());
        if (!op.IsDone() || op.HasErrors()) {
            outOfTime = outOfTime || watch->ranOut();
            return {};
        }
        Smoothed s;
        s.shape.shape = singleSolidOrSelf(op.Shape());
        if (!hasSolid(s.shape.shape) || !isValid(s.shape.shape) || !collapsingRounds(s.shape.shape, distance).empty()) {
            return {};
        }
        carryNames(op, body, s.shape);
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> now;
        TopExp::MapShapes(s.shape.shape, TopAbs_FACE, now);
        for (const TopoDS_Face& face : openFaces) {
            size_t before = s.open.size();
            for (const TopoDS_Shape& image : op.Modified(face)) {
                if (const int i = now.FindIndex(image); i > 0) {
                    s.open.push_back(TopoDS::Face(now(i)));
                }
            }
            if (const int i = now.FindIndex(face); i > 0 && s.open.size() == before) {
                s.open.push_back(TopoDS::Face(now(i)));
            }
            if (s.open.size() == before) {
                return {};
            }
        }
        return s;
    } catch (const Standard_Failure&) {
        return {};
    }
}

// The shell by booleans, for openings OCCT's thick solid cannot make: an open face that meets its
// neighbours tangentially, as the top of a box rounded all round. The body less its offset inwards
// (or its offset outwards less the body), less a slab where each open face was: the open face's
// offset pushed out through the wall. Flat open faces only; null when it does not work either.
// What is offset is `smoothed`: the body, or the body without the rounds that go to nothing.
NamedShape shellByBooleans(const NamedShape& body, const Smoothed& smoothed,
                           double thickness, bool outward, const std::string& feature, bool& outOfTime, bool& stopped) {
    const NamedShape& from = smoothed.shape;
    const std::vector<TopoDS_Face>& openFaces = smoothed.open;
    std::vector<gp_Dir> normals; // out of the material: each face as it sits in the body
    for (const TopoDS_Face& f : openFaces) {
        const auto plane = planeOfFace(f);
        if (!plane) {
            return {};
        }
        normals.push_back(plane->Axis().Direction());
    }
    GProp_GProps before;
    BRepGProp::VolumeProperties(body.shape, before);
    for (const GeomAbs_JoinType join : {GeomAbs_Intersection, GeomAbs_Arc}) {
        try {
            BRepOffsetAPI_MakeOffsetShape offset;
            Handle(Watch) watch = new Watch(kOffsetSeconds);
            offset.PerformByJoin(from.shape, outward ? thickness : -thickness, 1e-4, BRepOffset_Skin, false, false, join,
                                 false, watch->Start());
            if (watch->stopped()) {
                stopped = true;
                return {};
            }
            if (!offset.IsDone()) {
                outOfTime = outOfTime || watch->ranOut();
                continue;
            }
            const TopoDS_Shape other = singleSolidOrSelf(offset.Shape());
            if (!hasSolid(other)) {
                continue;
            }
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> otherFaces;
            TopExp::MapShapes(other, TopAbs_FACE, otherFaces);
            // Walls: the offset of each face; `source` says which face of the body each came from.
            NamedShape walls;
            walls.shape = other;
            NCollection_DataMap<TopoDS_Shape, TopoDS_Face, TopTools_ShapeMapHasher> source;
            for (const auto& [face, name] : from.faces) {
                for (const TopoDS_Shape& g : offset.Generated(face)) {
                    if (const int i = g.ShapeType() == TopAbs_FACE ? otherFaces.FindIndex(g) : 0; i > 0) {
                        walls.add(TopoDS::Face(otherFaces(i)), feature + "/Wall(" + name + ")");
                        source.Bind(otherFaces(i), face);
                    }
                }
            }
            // Slabs: each open face's offset, pushed through the wall (inwards a little beyond the
            // body, into the open air); their sides are the rims, named as the thick solid names them.
            NamedShape slabs;
            BRep_Builder builder;
            TopoDS_Compound slabShapes;
            builder.MakeCompound(slabShapes);
            bool everyFaceOpens = true;
            std::vector<std::pair<TopoDS_Face, gp_Dir>> openings; // the offsets of the open faces
            for (size_t k = 0; k < openFaces.size(); ++k) {
                bool opens = false;
                for (const TopoDS_Shape& g : offset.Generated(openFaces[k])) {
                    const int i = g.ShapeType() == TopAbs_FACE ? otherFaces.FindIndex(g) : 0;
                    if (i <= 0) {
                        continue;
                    }
                    const TopoDS_Face moved = TopoDS::Face(otherFaces(i));
                    BRepPrimAPI_MakePrism prism(moved, gp_Vec(normals[k]) * (outward ? -thickness : 1.01 * thickness));
                    if (!prism.IsDone()) {
                        continue;
                    }
                    for (TopExp_Explorer e(moved, TopAbs_EDGE); e.More(); e.Next()) {
                        std::string rim;
                        for (const TopoDS_Face& next : adjacentFaces(other, TopoDS::Edge(e.Current()))) {
                            if (next.IsSame(moved) || !source.IsBound(next)) {
                                continue;
                            }
                            if (const auto edge = sharedEdge(openFaces[k], source.Find(next))) {
                                if (const std::string name = edgeName(from, *edge); !name.empty()) {
                                    rim = feature + "/Rim(" + name + ")";
                                }
                            }
                        }
                        if (rim.empty()) {
                            continue;
                        }
                        for (const TopoDS_Shape& side : prism.Generated(e.Current())) {
                            if (side.ShapeType() == TopAbs_FACE) {
                                slabs.add(TopoDS::Face(side), rim);
                            }
                        }
                    }
                    builder.Add(slabShapes, prism.Shape());
                    openings.emplace_back(moved, normals[k]);
                    opens = true;
                }
                everyFaceOpens = everyFaceOpens && opens;
            }
            if (!everyFaceOpens) {
                continue;
            }
            // Where two openings meet, the strip between their slabs; where three do, the corner too.
            for (size_t i = 0; i < openings.size(); ++i) {
                for (size_t j = i + 1; j < openings.size(); ++j) {
                    const auto& [first, firstWay] = openings[i];
                    const auto& [second, secondWay] = openings[j];
                    const auto edge = sharedEdge(first, second);
                    const double cosine = firstWay.Dot(secondWay);
                    if (!edge || std::abs(cosine) > 1.0 - 1e-9) {
                        continue;
                    }
                    const double reach = (outward ? -1.0 : 1.01) * thickness * std::max(1.0, 1.0 / (1.0 + cosine));
                    const TopoDS_Shape side = BRepPrimAPI_MakePrism(*edge, gp_Vec(firstWay) * reach).Shape();
                    builder.Add(slabShapes, BRepPrimAPI_MakePrism(side, gp_Vec(secondWay) * reach).Shape());
                    for (size_t k = j + 1; k < openings.size(); ++k) {
                        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> corners;
                        TopExp::MapShapes(openings[k].first, TopAbs_VERTEX, corners);
                        for (TopExp_Explorer v(*edge, TopAbs_VERTEX); v.More(); v.Next()) {
                            if (corners.Contains(v.Current())) {
                                const TopoDS_Shape line = BRepPrimAPI_MakePrism(v.Current(), gp_Vec(firstWay) * reach).Shape();
                                const TopoDS_Shape square = BRepPrimAPI_MakePrism(line, gp_Vec(secondWay) * reach).Shape();
                                builder.Add(slabShapes, BRepPrimAPI_MakePrism(square, gp_Vec(openings[k].second) * reach).Shape());
                            }
                        }
                    }
                }
            }
            slabs.shape = slabShapes;
            BRepAlgoAPI_Cut cut;
            NCollection_List<TopoDS_Shape> arguments, tools;
            arguments.Append(outward ? other : body.shape);
            tools.Append(outward ? body.shape : other);
            addOperands(slabShapes, tools);
            cut.SetArguments(arguments);
            cut.SetTools(tools);
            Handle(Watch) cutWatch = new Watch(kOffsetSeconds);
            cut.Build(cutWatch->Start());
            if (cutWatch->stopped()) {
                stopped = true;
                return {};
            }
            if (!cut.IsDone() || cut.HasErrors()) {
                outOfTime = outOfTime || cutWatch->ranOut();
                continue;
            }
            cut.SimplifyResult(true, true);
            mendCones(cut.Shape());
            NamedShape r;
            r.shape = singleSolidOrSelf(cut.Shape());
            if (!hasSolid(r.shape) || !isValid(r.shape)) {
                continue;
            }
            // A shell: one solid, lighter than the body inwards (or than the offset outwards).
            GProp_GProps after;
            BRepGProp::VolumeProperties(r.shape, after);
            if (r.shape.ShapeType() != TopAbs_SOLID || after.Mass() <= 1e-9 * std::max(1.0, before.Mass()) ||
                (!outward && after.Mass() >= before.Mass() * (1.0 - 1e-9)) || overlapsItself(r.shape)) {
                continue;
            }
            carryNames(cut, body, r);
            carryNames(cut, walls, r);
            carryNames(cut, slabs, r);
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> inResult;
            TopExp::MapShapes(r.shape, TopAbs_FACE, inResult);
            int unnamed = 0;
            for (int i = 1; i <= inResult.Extent(); ++i) {
                if (r.namesOf(inResult(i)).empty()) {
                    r.add(TopoDS::Face(inResult(i)), feature + "/Face" + std::to_string(++unnamed));
                }
            }
            return r;
        } catch (const Standard_Failure&) {
            // try the next way
        }
    }
    return {};
}

} // namespace

} // namespace bl::kernel
