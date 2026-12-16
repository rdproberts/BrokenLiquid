#include "kernel/Features.h"

#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"
#include "sketch/Spline.h"

#include <BRepAlgoAPI_Check.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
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
#include <BRepPrimAPI_MakePrism.hxx>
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
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <chrono>
#include <array>
#include <atomic>
#include <cmath>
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
// threads too): when the check set by setStopCheck says so, or after `limit` seconds when one is
// given (0: none).
class Watch : public Message_ProgressIndicator {
public:
    explicit Watch(double limit = 0.0)
        : m_start(std::chrono::steady_clock::now()), m_operationStart(t_operationStart.value_or(m_start)), m_limit(limit) {}
    bool UserBreak() override {
        const auto now = std::chrono::steady_clock::now();
        if (m_limit > 0.0 && std::chrono::duration<double>(now - m_start).count() > m_limit) {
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
    double m_limit;
    std::atomic<bool> m_stopped{false};
    std::atomic<bool> m_ranOut{false};
};

// Even-odd test of a point against one closed polygon.
bool insidePolygon(const std::vector<P2>& poly, P2 p) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const P2 a = poly[i], b = poly[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
            in = !in;
        }
    }
    return in;
}

// A point inside the region (inside the outer loop, outside its holes).
std::optional<P2> interiorPoint(const Region& r) {
    const std::vector<P2>& poly = r.outer.polygon;
    double extent = 0.0;
    for (const P2& p : poly) {
        extent = std::max({extent, std::abs(p.x - poly.front().x), std::abs(p.y - poly.front().y)});
    }
    for (double eps : {1e-4, 1e-3, 1e-2}) {
        const double step = std::max(extent, 1.0) * eps;
        for (size_t i = 0; i < poly.size(); ++i) {
            const P2 a = poly[i], b = poly[(i + 1) % poly.size()];
            const P2 d = b - a;
            const double len = sketch::length(d);
            if (len < 1e-12) {
                continue;
            }
            const P2 inward{-d.y / len, d.x / len}; // left of a counter-clockwise outline
            const P2 p = (a + b) * 0.5 + inward * step;
            if (sketch::regionContains(r, p)) {
                return p;
            }
        }
    }
    return std::nullopt;
}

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
        } else if (isFreeform(*c)) {
            // The piece as a curve of its own from its lower parameter to its higher one, its end
            // poles put exactly on the contour's vertices; walked the other way, the edge is reversed.
            const bool reversed = piece.t1 < piece.t0;
            sketch::BSpline part = sketch::segment(*sketch::splineOf(s, *c), std::min(piece.t0, piece.t1), std::max(piece.t0, piece.t1));
            const P2 next = loop.pieces[(i + 1) % n].start;
            part.poles.front() = reversed ? next : piece.start;
            part.poles.back() = reversed ? piece.start : next;
            BRepBuilderAPI_MakeEdge make(curveOf(part, map), reversed ? b : a, reversed ? a : b, part.first(), part.last());
            if (!make.IsDone()) {
                fail(error, "could not make an edge for " + s.name(c->id));
                return {};
            }
            edge = make.Edge();
            if (reversed) {
                edge.Reverse();
            }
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
    std::vector<int> out;
    const auto& regions = contours.regions;
    // Each hole's box, [x0, y0, x1, y1]: a point outside it is outside the hole.
    std::vector<std::vector<std::array<double, 4>>> boxes(regions.size());
    for (size_t j = 0; j < regions.size(); ++j) {
        for (const Loop& hole : regions[j].holes) {
            std::array<double, 4> b{1e300, 1e300, -1e300, -1e300};
            for (const P2& q : hole.polygon) {
                b = {std::min(b[0], q.x), std::min(b[1], q.y), std::max(b[2], q.x), std::max(b[3], q.y)};
            }
            boxes[j].push_back(b);
        }
    }
    for (size_t i = 0; i < regions.size(); ++i) {
        const std::optional<P2> p = interiorPoint(regions[i]);
        if (!p) {
            continue;
        }
        int depth = 0; // how many islands (holes of other regions) the region sits in
        for (size_t j = 0; j < regions.size(); ++j) {
            if (j == i) {
                continue;
            }
            for (size_t h = 0; h < regions[j].holes.size(); ++h) {
                const std::array<double, 4>& b = boxes[j][h];
                if (p->x >= b[0] && p->x <= b[2] && p->y >= b[1] && p->y <= b[3] &&
                    insidePolygon(regions[j].holes[h].polygon, *p)) {
                    ++depth;
                }
            }
        }
        if (depth % 2 == 0) {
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
    for (int index : regions) {
        if (index < 0 || index >= static_cast<int>(contours.regions.size())) {
            continue;
        }
        const Region& region = contours.regions[static_cast<size_t>(index)];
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
    NamedShape result;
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
        if (result.isNull()) {
            result = std::move(part);
            continue;
        }
        result = fuse(result, part, error);
        if (result.isNull()) {
            return {};
        }
    }
    return result;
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

// Runs a fillet/chamfer maker and names its result; `role` names the new faces.
template <class Maker>
NamedShape finishEdgeOp(Maker& op, const NamedShape& body, const std::string& feature, const std::string& role,
                        const char* what, std::string* error) {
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
    if (!isValid(r.shape)) {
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

NamedShape fillet(const NamedShape& body, const std::vector<TopoDS_Edge>& edges, double radius,
                  const std::string& feature, std::string* error, double endRadius) {
    if (edges.empty()) {
        fail(error, "no edges");
        return {};
    }
    if (!usableSize(radius, "radius", error) || (endRadius != 0.0 && !usableSize(endRadius, "end radius", error))) {
        return {};
    }
    try {
        BRepFilletAPI_MakeFillet op(body.shape);
        const bool variable = endRadius > 0.0 && std::abs(endRadius - radius) > 1e-9;
        for (const TopoDS_Edge& e : edges) {
            if (!variable) {
                op.Add(radius, e);
            } else if (op.Contour(e) == 0) { // once a chain: the radius runs along all of it
                op.Add(radius, endRadius, e);
            }
        }
        return finishEdgeOp(op, body, feature, "Blend", "fillet", error);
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
        BRepFilletAPI_MakeChamfer op(body.shape);
        for (const ChamferEdge& e : edges) {
            if (distance2 > 1e-7 && !e.face.IsNull()) {
                op.Add(distance1, distance2, e.edge, e.face);
            } else {
                op.Add(distance1, e.edge);
            }
        }
        return finishEdgeOp(op, body, feature, "Chamfer", "chamfer", error);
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
        BRepFilletAPI_MakeChamfer op(body.shape);
        for (const ChamferEdge& e : edges) {
            if (e.face.IsNull()) {
                fail(error, "an edge has no face to measure from");
                return {};
            }
            op.AddDA(distance, angleDegrees * std::numbers::pi / 180.0, e.edge, e.face);
        }
        return finishEdgeOp(op, body, feature, "Chamfer", "chamfer", error);
    } catch (const Standard_Failure& e) {
        fail(error, thrown(e));
        return {};
    }
}

namespace {

// Offsets of free-form bodies can take minutes before they fail (a lofted handle shelled inwards: nine
// minutes, the program frozen meanwhile). Each try gets kOffsetSeconds; a try that would have needed
// longer fails as if it could not be made.
constexpr double kOffsetSeconds = 8.0;

bool offsetCollapsesARound(const TopoDS_Shape& body, double distance);
NamedShape shellByBooleans(const NamedShape& body, const std::vector<TopoDS_Face>& openFaces, double thickness,
                           bool outward, const std::string& feature, bool& outOfTime, bool& stopped);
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
    // Sharp wall corners first (as drawn); rounded joins where sharp ones cannot be built (faces
    // that meet tangentially). OCCT's full intersection mode is slower but copes with more shapes.
    const std::pair<GeomAbs_JoinType, bool> attempts[] = {
        {GeomAbs_Intersection, false}, {GeomAbs_Intersection, true}, {GeomAbs_Arc, true}, {GeomAbs_Arc, false}};
    bool outOfTime = false;
    for (const auto& [join, intersect] : attempts) {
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
    if (NamedShape r = shellByBooleans(body, openFaces, thickness, outward, feature, outOfTime, stopped); !r.isNull()) {
        return r;
    }
    if (stopped) {
        fail(error, kStopped);
        return {};
    }
    if (offsetCollapsesARound(body.shape, outward ? thickness : -thickness)) {
        fail(error, "the walls are thicker than the radius of a curved face they go round (a round, a hole or a "
                    "pin): make them thinner than that");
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

} // namespace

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

// One profile face swept along `path` without turning (a fixed trihedron, which only the pipe
// shell offers): the solid of its outer loop less those of its islands.
NamedShape sweepFixed(const TopoDS_Face& face, const TopoDS_Wire& path,
                      const std::vector<std::pair<TopoDS_Edge, sketch::Id>>& edges, const std::string& feature,
                      const std::string& sketchKey, std::string* error) {
    const gp_Ax2 frame = BRepAdaptor_Surface(face).Plane().Position().Ax2();
    const auto one = [&](const TopoDS_Wire& wire) {
        BRepOffsetAPI_MakePipeShell op(path);
        op.SetMode(frame);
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

NamedShape roundSweep(const TopoDS_Wire& path, double radius, const std::string& feature,
                      const std::string& side, std::string* error, bool helix) {
    const auto along = startDirection(path);
    if (!along) {
        fail(error, "the path needs a start direction");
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
            const std::optional<gp_Dir> along = startDirection(path);
            if (surface.GetType() == GeomAbs_Plane && along &&
                std::abs(surface.Plane().Axis().Direction().Dot(*along)) < 0.01) {
                fail(error, "the profile lies along the path: sketch it on a plane the path goes through");
                return {};
            }
            NamedShape part;
            if (keepNormal) {
                part = sweepFixed(face, path, profile.edges, feature, sketchKey, error);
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

NamedShape loft(const std::vector<LoftSection>& sections, bool ruled, const std::string& feature, std::string* error) {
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
    try {
        BRepOffsetAPI_ThruSections op(true, ruled, 1e-6);
        op.CheckCompatibility(true);
        for (const LoftSection& s : sections) {
            op.AddWire(BRepTools::OuterWire(s.profile.faces.front()));
        }
        Handle(Watch) watch = new Watch();
        op.Build(watch->Start());
        if (!op.IsDone()) {
            fail(error, watch->stopped() ? kStopped : kNoReason);
            return {};
        }
        NamedShape part = nameSwept(op, sections.front().profile.edges, feature, sections.front().sketchKey);
        if (!hasSolid(part.shape) || !isValid(part.shape)) {
            fail(error, "the lofted body is not valid (do the profiles cross or twist?)");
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

NamedShape fuse(const NamedShape& a, const NamedShape& b, std::string* error, bool simplify) {
    BRepAlgoAPI_Fuse op;
    if (!runBoolean(op, a.shape, b.shape, error)) {
        return {};
    }
    if (simplify) {
        op.SimplifyResult(true, true);
    }
    NamedShape r;
    r.shape = singleSolidOrSelf(op.Shape());
    carryNames(op, a, r);
    carryNames(op, b, r);
    if (!isValid(r.shape)) {
        fail(error, "the union made an invalid body");
        return {};
    }
    return r;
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

NamedShape cut(const NamedShape& body, const NamedShape& tool, std::string* error, bool simplify) {
    BRepAlgoAPI_Cut op;
    if (!runBoolean(op, body.shape, tool.shape, error)) {
        return {};
    }
    if (simplify) {
        op.SimplifyResult(true, true);
    }
    NamedShape r;
    r.shape = singleSolidOrSelf(op.Shape());
    carryNames(op, body, r);
    carryNames(op, tool, r);
    if (!isValid(r.shape)) {
        fail(error, "the cut made an invalid body");
        return {};
    }
    return r;
}

NamedShape common(const NamedShape& a, const NamedShape& b, std::string* error) {
    BRepAlgoAPI_Common op;
    if (!runBoolean(op, a.shape, b.shape, error)) {
        return {};
    }
    op.SimplifyResult(true, true);
    NamedShape r;
    r.shape = singleSolidOrSelf(op.Shape());
    carryNames(op, a, r);
    carryNames(op, b, r);
    if (!isValid(r.shape)) {
        fail(error, "the intersection made an invalid body");
        return {};
    }
    return r;
}

bool touches(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    Bnd_Box ba, bb;
    BRepBndLib::Add(a, ba);
    BRepBndLib::Add(b, bb);
    ba.Enlarge(1e-6);
    if (ba.IsOut(bb)) {
        return false;
    }
    BRepExtrema_DistShapeShape dist(a, b);
    return dist.IsDone() && dist.Value() < 1e-6;
}

bool hasSolid(const TopoDS_Shape& shape) {
    return !shape.IsNull() && TopExp_Explorer(shape, TopAbs_SOLID).More();
}

void setStopCheck(StopCheck check) { g_stopCheck = check; }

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

// Whether offsetting the body by `distance` (negative: inwards) shrinks a curved face of it to nothing:
// a convex cylinder, sphere or torus tube (a round, a pin) no larger than the distance inwards, a
// concave one (a hole, a round inside a corner) outwards.
// OCCT's offset of the whole body can take minutes over such a face before it gives up.
bool offsetCollapsesARound(const TopoDS_Shape& body, double distance) {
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
            return true;
        }
    }
    return false;
}

// The shell by booleans, for openings OCCT's thick solid cannot make: an open face that meets its
// neighbours tangentially, as the top of a box rounded all round. The body less its offset inwards
// (or its offset outwards less the body), less a slab where each open face was: the open face's
// offset pushed out through the wall. Flat open faces only; null when it does not work either.
NamedShape shellByBooleans(const NamedShape& body, const std::vector<TopoDS_Face>& openFaces, double thickness,
                           bool outward, const std::string& feature, bool& outOfTime, bool& stopped) {
    std::vector<gp_Dir> normals; // out of the material: each face as it sits in the body
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> bodyFaces;
    TopExp::MapShapes(body.shape, TopAbs_FACE, bodyFaces);
    for (const TopoDS_Face& f : openFaces) {
        const int i = bodyFaces.FindIndex(f);
        const auto plane = i > 0 ? planeOfFace(bodyFaces(i)) : std::nullopt;
        if (!plane) {
            return {};
        }
        normals.push_back(plane->Axis().Direction());
    }
    if (offsetCollapsesARound(body.shape, outward ? thickness : -thickness)) {
        return {};
    }
    GProp_GProps before;
    BRepGProp::VolumeProperties(body.shape, before);
    for (const GeomAbs_JoinType join : {GeomAbs_Intersection, GeomAbs_Arc}) {
        try {
            BRepOffsetAPI_MakeOffsetShape offset;
            Handle(Watch) watch = new Watch(kOffsetSeconds);
            offset.PerformByJoin(body.shape, outward ? thickness : -thickness, 1e-4, BRepOffset_Skin, false, false, join,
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
            for (const auto& [face, name] : body.faces) {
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
                                if (const std::string name = edgeName(body, *edge); !name.empty()) {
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
                    opens = true;
                }
                everyFaceOpens = everyFaceOpens && opens;
            }
            if (!everyFaceOpens) {
                continue;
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
            NamedShape r;
            r.shape = singleSolidOrSelf(cut.Shape());
            if (!hasSolid(r.shape) || !isValid(r.shape)) {
                continue;
            }
            // A shell: one solid, lighter than the body inwards (or than the offset outwards).
            GProp_GProps after;
            BRepGProp::VolumeProperties(r.shape, after);
            if (r.shape.ShapeType() != TopAbs_SOLID || after.Mass() <= 1e-9 * std::max(1.0, before.Mass()) ||
                (!outward && after.Mass() >= before.Mass() * (1.0 - 1e-9))) {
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
