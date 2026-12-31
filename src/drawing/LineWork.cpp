#include "drawing/LineWork.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <Geom2d_Curve.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <unordered_map>

namespace bl::drawing {
namespace {

using ShapeMap = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;
using AncestorMap = NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher>;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

bool sameSurface(const TopoDS_Face& a, const TopoDS_Face& b) {
    const BRepAdaptor_Surface s(a), t(b);
    if (s.GetType() != t.GetType()) {
        return false;
    }
    switch (s.GetType()) {
    case GeomAbs_Plane: return true; // they are smooth at the edge already
    case GeomAbs_Cylinder:
        return std::abs(s.Cylinder().Radius() - t.Cylinder().Radius()) < 1e-6 &&
               (s.Cylinder().Axis().IsCoaxial(t.Cylinder().Axis(), 1e-9, 1e-6) ||
                s.Cylinder().Axis().IsCoaxial(t.Cylinder().Axis().Reversed(), 1e-9, 1e-6));
    case GeomAbs_Sphere:
        return std::abs(s.Sphere().Radius() - t.Sphere().Radius()) < 1e-6 &&
               s.Sphere().Location().Distance(t.Sphere().Location()) < 1e-6;
    case GeomAbs_Cone:
        return std::abs(std::abs(s.Cone().SemiAngle()) - std::abs(t.Cone().SemiAngle())) < 1e-9 &&
               s.Cone().Apex().Distance(t.Cone().Apex()) < 1e-6;
    case GeomAbs_Torus:
        return std::abs(s.Torus().MajorRadius() - t.Torus().MajorRadius()) < 1e-6 &&
               std::abs(s.Torus().MinorRadius() - t.Torus().MinorRadius()) < 1e-6 &&
               s.Torus().Location().Distance(t.Torus().Location()) < 1e-6;
    default: {
        TopLoc_Location la, lb;
        return BRep_Tool::Surface(a, la) == BRep_Tool::Surface(b, lb) && la == lb;
    }
    }
}

} // namespace

std::optional<gp_Dir> normalBeside(const TopoDS_Edge& edge, const TopoDS_Face& face, double t) {
    double first = 0.0, last = 0.0;
    const Handle(Geom2d_Curve) flat = BRep_Tool::CurveOnSurface(edge, face, first, last);
    if (flat.IsNull()) {
        return std::nullopt;
    }
    const gp_Pnt2d uv = flat->Value(first + t * (last - first));
    const BRepAdaptor_Surface s(face);
    BRepLProp_SLProps props(s, uv.X(), uv.Y(), 1, 1e-7);
    if (!props.IsNormalDefined()) {
        return std::nullopt;
    }
    return face.Orientation() == TopAbs_REVERSED ? props.Normal().Reversed() : props.Normal();
}

bool smoothAt(const TopoDS_Edge& edge, const TopoDS_Face& a, const TopoDS_Face& b) {
    for (const double t : {0.5, 0.1, 0.9}) {
        const std::optional<gp_Dir> na = normalBeside(edge, a, t), nb = normalBeside(edge, b, t);
        if (!na || !nb || na->Dot(*nb) < 1.0 - 1e-5) {
            return false;
        }
    }
    return true;
}

Curve2 simplified(std::vector<P2> pts, double tol) {
    const P2 a = pts.front(), b = pts.back();
    size_t far = 0;
    double reach = 0.0;
    for (size_t i = 1; i < pts.size(); ++i) {
        if (const double d = sketch::length(pts[i] - a); d > reach) {
            reach = d;
            far = i;
        }
    }
    if (reach < 1e-12) {
        return Curve2::line(a, b);
    }
    // A line? Then its whole extent: a circle seen edge on goes there and back.
    const P2 dir = (pts[far] - a) * (1.0 / reach);
    double lo = 0.0, hi = 0.0;
    bool straight = true;
    for (const P2& p : pts) {
        if (std::abs(sketch::cross(dir, p - a)) > tol) {
            straight = false;
            break;
        }
        lo = std::min(lo, sketch::dot(dir, p - a));
        hi = std::max(hi, sketch::dot(dir, p - a));
    }
    if (straight) {
        return Curve2::line(a + dir * lo, a + dir * hi);
    }
    // An arc? The circle through three points far apart, with every other point on it.
    const P2 u = pts[pts.size() / 3] - a, v = pts[2 * pts.size() / 3] - a;
    const double d = 2.0 * sketch::cross(u, v);
    if (pts.size() >= 6 && std::abs(d) > 1e-12) {
        const double uu = sketch::dot(u, u), vv = sketch::dot(v, v);
        const P2 c = a + P2{(v.y * uu - u.y * vv) / d, (u.x * vv - v.x * uu) / d};
        const double r = sketch::length(a - c);
        bool round = r < 1e3 * reach;
        for (size_t i = 0; round && i < pts.size(); ++i) {
            round = std::abs(sketch::length(pts[i] - c) - r) <= 0.1 * tol;
        }
        if (round) {
            const double start = std::atan2(a.y - c.y, a.x - c.x);
            double sweep = 0.0;
            for (size_t i = 1; i < pts.size(); ++i) {
                const P2 p = pts[i - 1] - c, q = pts[i] - c;
                sweep += std::atan2(sketch::cross(p, q), sketch::dot(p, q));
            }
            if (sketch::length(a - b) < tol && std::abs(sweep) > std::numbers::pi) {
                sweep = kTwoPi;
            }
            return sweep > 0.0 ? Curve2::arc(c, r, start, sweep) : Curve2::arc(c, r, start + sweep, -sweep);
        }
    }
    return Curve2::polyline(std::move(pts));
}

// --- Finding by place -------------------------------------------------------------------------------

BoxGrid::BoxGrid(const Box2& area, double margin) : m_area(area.grown(margin)) {
    m_dx = std::max(m_area.width(), 1e-9) / kCells;
    m_dy = std::max(m_area.height(), 1e-9) / kCells;
    m_cells.resize(static_cast<size_t>(kCells) * kCells);
}

int BoxGrid::cellAt(double v, double from, double size) {
    return static_cast<int>(std::clamp((v - from) / size, 0.0, kCells - 1.0));
}

void BoxGrid::add(int id, const Box2& box) {
    visit(box, [id](std::vector<int>& cell) { cell.push_back(id); });
    if (m_seen.size() <= static_cast<size_t>(id)) {
        m_seen.resize(id + 1, 0);
    }
}

// --- Where a line comes from ------------------------------------------------------------------------

SourceFinder::SourceFinder(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, double tolerance,
                           const Box2& area)
    : m_axes(axes), m_tol(tolerance), m_grid(area, 2.0 * tolerance) {
    for (int b = 0; b < static_cast<int>(bodies.size()); ++b) {
        ShapeMap edges, faces;
        TopExp::MapShapes(bodies[b].shape, TopAbs_EDGE, edges);
        AncestorMap owners;
        TopExp::MapShapesAndAncestors(bodies[b].shape, TopAbs_EDGE, TopAbs_FACE, owners);
        for (int i = 1; i <= edges.Extent(); ++i) {
            const TopoDS_Edge edge = TopoDS::Edge(edges(i));
            const int at = owners.FindIndex(edge);
            if (at <= 0 || owners(at).IsEmpty()) {
                addEdge(b, edge, TopoDS_Face(), Sort::Corner);
                continue;
            }
            const TopoDS_Face first = TopoDS::Face(owners(at).First()), last = TopoDS::Face(owners(at).Last());
            Sort sort = Sort::Corner;
            if (!BRep_Tool::Degenerated(edge)) {
                if (BRep_Tool::IsClosed(edge, first)) {
                    sort = Sort::Seam;
                } else if (!first.IsSame(last) && smoothAt(edge, first, last)) {
                    sort = sameSurface(first, last) ? Sort::Seam : Sort::Smooth;
                }
            }
            addEdge(b, edge, first, sort);
        }
        TopExp::MapShapes(bodies[b].shape, TopAbs_FACE, faces);
        for (int i = 1; i <= faces.Extent(); ++i) {
            addFace(b, TopoDS::Face(faces(i)));
        }
    }
}

void SourceFinder::addEdge(int body, const TopoDS_Edge& edge, const TopoDS_Face& face, Sort sort) {
    if (BRep_Tool::Degenerated(edge)) {
        return;
    }
    SeenEdge e{body, edge, face, sort, {}, {}, {}};
    const auto add = [&](const gp_Pnt& p) {
        e.points.push_back(m_axes.project(p));
        e.depth.push_back(m_axes.depth(p));
        e.box.add(e.points.back());
    };
    try {
        BRepAdaptor_Curve c(edge);
        if (c.GetType() == GeomAbs_Line) {
            add(c.Value(c.FirstParameter()));
            add(c.Value(c.LastParameter()));
        } else {
            GCPnts_QuasiUniformDeflection points(c, 0.25 * m_tol);
            for (int i = 1; points.IsDone() && i <= points.NbPoints(); ++i) {
                add(points.Value(i));
            }
        }
    } catch (const Standard_Failure&) {
        return;
    }
    if (e.points.size() < 2) {
        return;
    }
    e.box = e.box.grown(m_tol);
    m_grid.add(static_cast<int>(m_edges.size()), e.box);
    m_edges.push_back(std::move(e));
}

void SourceFinder::addFace(int body, const TopoDS_Face& face) {
    const ViewAxes& axes = m_axes;
    const BRepAdaptor_Surface s(face);
    SeenFace f{};
    f.body = body;
    f.face = face;
    if (s.GetType() == GeomAbs_Sphere) {
        f.sphere = true;
        f.center = axes.project(s.Sphere().Location());
        f.radius = s.Sphere().Radius();
        f.depth = axes.depth(s.Sphere().Location());
    } else if (s.GetType() == GeomAbs_Cylinder) {
        const gp_Cylinder cylinder = s.Cylinder();
        const P2 along = axes.project(cylinder.Axis().Direction());
        const double length = sketch::length(along);
        if (length < 1e-6) {
            return; // seen along its axis: no outline
        }
        f.center = axes.project(cylinder.Location());
        f.along = along * (1.0 / length);
        f.radius = cylinder.Radius();
        // Seen at an angle, the outline's ends move by what the tilt adds.
        const double tilt = f.radius * std::sqrt(std::max(0.0, 1.0 - length * length));
        f.from = std::min(s.FirstVParameter(), s.LastVParameter()) * length - tilt;
        f.to = std::max(s.FirstVParameter(), s.LastVParameter()) * length + tilt;
        f.depth = axes.depth(cylinder.Location());
    } else if (s.GetType() == GeomAbs_Cone) {
        const gp_Cone cone = s.Cone();
        const P2 along = axes.project(cone.Axis().Direction());
        if (sketch::length(along) < 1.0 - 1e-9) {
            return; // only square on do the outlines lie in a plane with the axis
        }
        f.center = axes.project(cone.Location());
        f.along = along;
        f.radius = cone.RefRadius();
        f.slope = std::tan(cone.SemiAngle());
        const double step = std::cos(cone.SemiAngle());
        f.from = std::min(s.FirstVParameter(), s.LastVParameter()) * step;
        f.to = std::max(s.FirstVParameter(), s.LastVParameter()) * step;
        f.depth = axes.depth(cone.Location());
    } else {
        return;
    }
    m_faces.push_back(std::move(f));
}

void SourceFinder::find(ViewLine& line) {
    if (line.kind == LineKind::Silhouette || line.kind == LineKind::HiddenSilhouette) {
        findFace(line);
    } else {
        findEdge(line);
    }
}

std::vector<ViewLine> SourceFinder::findAll(ViewLine line) {
    find(line);
    const bool straight = line.curve.type == Curve2::Type::Line;
    if (line.body >= 0 || (!straight && line.curve.type != Curve2::Type::Polyline)) {
        return {std::move(line)};
    }
    std::vector<ViewLine> out;
    const std::vector<P2> points = straight ? edgeEndsOn(line.curve) : line.curve.points;
    for (size_t i = 1; i < points.size(); ++i) {
        ViewLine piece{line.kind, Curve2::line(points[i - 1], points[i]), -1, {}, {}};
        find(piece);
        ViewLine* last = out.empty() ? nullptr : &out.back();
        const bool same = last && last->body == piece.body && last->kind == piece.kind && last->edge.IsSame(piece.edge) &&
                          last->face.IsSame(piece.face);
        if (!same) {
            out.push_back(std::move(piece));
            continue;
        }
        if (straight) {
            last->curve = Curve2::line(last->curve.a, points[i]);
            continue;
        }
        std::vector<P2> longer = last->curve.type == Curve2::Type::Polyline ? last->curve.points
                                                                           : std::vector<P2>{last->curve.a, last->curve.b};
        longer.push_back(points[i]);
        last->curve = Curve2::polyline(std::move(longer));
    }
    return out;
}

std::vector<P2> SourceFinder::edgeEndsOn(const Curve2& line) {
    const P2 along = line.b - line.a;
    const double length = sketch::length(along);
    if (length <= m_tol) {
        return {line.a, line.b};
    }
    std::vector<double> at;
    const Box2 box = line.box().grown(m_tol);
    m_grid.near(box, [&](int id) {
        const SeenEdge& e = m_edges[id];
        double from = std::numeric_limits<double>::max(), to = -from;
        for (const P2& p : e.points) {
            const P2 off = p - line.a;
            if (std::abs(along.x * off.y - along.y * off.x) > m_tol * length) {
                return; // it only crosses the line, or runs beside it
            }
            const double t = (along.x * off.x + along.y * off.y) / length;
            from = std::min(from, t), to = std::max(to, t);
        }
        for (const double t : {from, to}) {
            if (t > m_tol && t < length - m_tol) {
                at.push_back(t);
            }
        }
    });
    std::sort(at.begin(), at.end());
    std::vector<P2> out{line.a};
    double last = 0.0;
    for (const double t : at) {
        if (t - last > m_tol) {
            out.push_back(line.a + along * (t / length));
            last = t;
        }
    }
    out.push_back(line.b);
    return out;
}

template <typename F>
void SourceFinder::edgesAlong(const ViewLine& line, F f) {
    std::vector<P2> probes;
    const int steps = line.curve.type == Curve2::Type::Line ? 2 : 6;
    for (int i = 0; i <= steps; ++i) {
        probes.push_back(line.curve.at(static_cast<double>(i) / steps));
    }
    const Box2 box = line.curve.box().grown(m_tol);
    m_grid.near(box, [&](int id) {
        const SeenEdge& e = m_edges[id];
        if (!e.box.overlaps(box)) {
            return;
        }
        // How far the edge is from each probe, and how deep it lies at the middle one.
        double depth = 0.0;
        for (const P2& p : probes) {
            double nearest = std::numeric_limits<double>::max();
            for (size_t i = 1; i < e.points.size(); ++i) {
                P2 q;
                const double d = segmentDistance(p, e.points[i - 1], e.points[i], &q);
                if (d < nearest) {
                    nearest = d;
                    if (&p == &probes[steps / 2]) {
                        const double len = sketch::length(e.points[i] - e.points[i - 1]);
                        const double t = len > 0.0 ? sketch::length(q - e.points[i - 1]) / len : 0.0;
                        depth = e.depth[i - 1] + t * (e.depth[i] - e.depth[i - 1]);
                    }
                }
            }
            if (nearest > m_tol) {
                return;
            }
        }
        f(e, depth);
    });
}

void SourceFinder::findEdge(ViewLine& line) {
    const SeenEdge* best = nullptr;
    double nearest = 0.0;
    edgesAlong(line, [&](const SeenEdge& e, double depth) {
        if (!best || depth > nearest) {
            best = &e;
            nearest = depth;
        }
    });
    if (!best) {
        return;
    }
    line.body = best->body;
    if (!best->face.IsNull() && BRep_Tool::IsClosed(best->edge, best->face)) {
        // Where the seam of a round face is drawn, the face turns away from the viewer.
        line.kind = line.hidden() ? LineKind::HiddenSilhouette : LineKind::Silhouette;
        line.face = best->face;
    } else {
        line.edge = best->edge;
    }
}

SourceFinder::Sort SourceFinder::sortOf(const ViewLine& line) {
    std::optional<Sort> sort;
    edgesAlong(line, [&sort](const SeenEdge& e, double) { sort = sort ? std::min(*sort, e.sort) : e.sort; });
    return sort.value_or(Sort::Corner);
}

bool SourceFinder::onOutline(const ViewLine& line) {
    bool found = false;
    edgesAlong(line, [&](const SeenEdge& e, double) {
        if (found || e.face.IsNull()) {
            return;
        }
        double first = 0.0, last = 0.0;
        const Handle(Geom2d_Curve) flat = BRep_Tool::CurveOnSurface(e.edge, e.face, first, last);
        if (flat.IsNull()) {
            return;
        }
        BRepAdaptor_Surface surface(e.face);
        for (const double t : {0.1, 0.5, 0.9}) {
            const gp_Pnt2d uv = flat->Value(first + t * (last - first));
            gp_Pnt p;
            gp_Vec du, dv;
            surface.D1(uv.X(), uv.Y(), p, du, dv);
            const gp_Vec n = du.Crossed(dv);
            if (n.Magnitude() < 1e-12 || std::abs(n.Normalized().Dot(gp_Vec(m_axes.normal))) > 1e-5) {
                return;
            }
        }
        found = true;
    });
    return found;
}

void SourceFinder::findFace(ViewLine& line) const {
    const SeenFace* best = nullptr;
    for (const SeenFace& f : m_faces) {
        const auto on = [&](P2 p) {
            if (f.sphere) {
                return std::abs(sketch::length(p - f.center) - f.radius) < m_tol;
            }
            const double t = sketch::dot(p - f.center, f.along);
            const double radius = std::abs(f.radius + t * f.slope);
            return std::abs(std::abs(sketch::cross(f.along, p - f.center)) - radius) < m_tol && t > f.from - m_tol &&
                   t < f.to + m_tol;
        };
        if ((f.sphere || line.curve.type == Curve2::Type::Line) && on(line.curve.a) && on(line.curve.b) &&
            on(line.curve.at(0.5)) && (!best || f.depth > best->depth)) {
            best = &f;
        }
    }
    if (best) {
        line.face = best->face;
        line.body = best->body;
    }
}

// --- Each place once ------------------------------------------------------------------------------------

std::vector<Curve2> Overlaps::uncovered(const Curve2& c) {
    Stretches taken;
    const Box2 box = c.box().grown(m_tol);
    m_grid.near(box, [&](int id) {
        const Curve2& o = m_curves[id];
        if (!m_boxes[id].overlaps(box)) {
            return;
        }
        if (c.type == Curve2::Type::Line && o.type == Curve2::Type::Line) {
            lineOnLine(c, o, taken);
        } else if (c.type == Curve2::Type::Arc && o.type == Curve2::Type::Arc) {
            arcOnArc(c, o, taken);
        } else if (c.type == Curve2::Type::Polyline || o.type == Curve2::Type::Polyline) {
            piecewise(c, o, taken);
        }
    });
    if (taken.empty()) {
        return {c};
    }
    std::sort(taken.begin(), taken.end());
    const double smallest = 2.0 * m_tol / std::max(c.length(), 1e-9);
    std::vector<Curve2> out;
    double from = 0.0;
    for (const auto& [t0, t1] : taken) {
        if (t0 - from > smallest) {
            out.push_back(c.part(from, t0));
        }
        from = std::max(from, t1);
    }
    if (1.0 - from > smallest) {
        out.push_back(c.part(from, 1.0));
    }
    return out;
}

void Overlaps::accept(const Curve2& c) {
    m_curves.push_back(c);
    m_boxes.push_back(c.box().grown(m_tol));
    m_grid.add(static_cast<int>(m_curves.size()) - 1, m_boxes.back());
}

namespace {

void addStretch(double t0, double t1, std::vector<std::pair<double, double>>& taken) {
    t0 = std::max(t0, 0.0);
    t1 = std::min(t1, 1.0);
    if (t1 > t0) {
        taken.emplace_back(t0, t1);
    }
}

} // namespace

void Overlaps::lineOnLine(const Curve2& c, const Curve2& o, Stretches& taken) const {
    const P2 d = c.b - c.a;
    const double len = sketch::length(d);
    if (len < 1e-12) {
        return;
    }
    const P2 u = d * (1.0 / len);
    const double t0 = sketch::dot(u, o.a - c.a) / len, t1 = sketch::dot(u, o.b - c.a) / len;
    if (std::abs(t1 - t0) * len <= 2.0 * m_tol) {
        return; // a short one, or one across it
    }
    // Off the line where the two run side by side?
    const double h0 = sketch::cross(u, o.a - c.a), h1 = sketch::cross(u, o.b - c.a);
    const double from = std::max(std::min(t0, t1), 0.0), to = std::min(std::max(t0, t1), 1.0);
    const auto height = [&](double t) { return h0 + (h1 - h0) * (t - t0) / (t1 - t0); };
    if (from < to && std::abs(height(from)) <= m_tol && std::abs(height(to)) <= m_tol) {
        addStretch(from, to, taken);
    }
}

void Overlaps::arcOnArc(const Curve2& c, const Curve2& o, Stretches& taken) const {
    if (sketch::length(c.center - o.center) > m_tol || std::abs(c.radius - o.radius) > m_tol) {
        return;
    }
    if (o.isCircle()) {
        addStretch(0.0, 1.0, taken);
        return;
    }
    double s = std::fmod(o.start - c.start, kTwoPi);
    if (s < 0.0) {
        s += kTwoPi;
    }
    for (const double from : {s - kTwoPi, s}) { // it can go round past this one's start
        addStretch(from / c.sweep, (from + o.sweep) / c.sweep, taken);
    }
}

// Curves that are not both lines or both arcs: stretch by stretch.
void Overlaps::piecewise(const Curve2& c, const Curve2& o, Stretches& taken) const {
    const bool poly = c.type == Curve2::Type::Polyline;
    const int n = poly ? static_cast<int>(c.points.size()) - 1 : 16;
    const double total = c.length();
    double along = 0.0;
    for (int i = 0; i < n && total > 0.0; ++i) {
        double t0 = static_cast<double>(i) / n, t1 = static_cast<double>(i + 1) / n;
        if (poly) {
            t0 = along / total;
            along += sketch::length(c.points[i + 1] - c.points[i]);
            t1 = along / total;
        }
        const P2 p = poly ? c.points[i] : c.at(t0), q = poly ? c.points[i + 1] : c.at(t1);
        if (distanceTo(o, p) <= m_tol && distanceTo(o, q) <= m_tol && distanceTo(o, (p + q) * 0.5) <= m_tol) {
            addStretch(t0, t1, taken);
        }
    }
}

// --- Joining ------------------------------------------------------------------------------------------

namespace {

// Joins `c` to `into` when they are stretches of the same line or arc, or polylines, that meet.
bool join(Curve2& into, const Curve2& c, double tol) {
    if (into.type != c.type) {
        return false;
    }
    if (c.type == Curve2::Type::Line) {
        const double len = sketch::length(into.b - into.a);
        if (len < 1e-12) {
            return false;
        }
        const P2 u = (into.b - into.a) * (1.0 / len);
        const double s0 = sketch::dot(u, c.a - into.a), s1 = sketch::dot(u, c.b - into.a);
        if (std::abs(sketch::cross(u, c.a - into.a)) > tol || std::abs(sketch::cross(u, c.b - into.a)) > tol ||
            std::min(s0, s1) > len + tol || std::max(s0, s1) < -tol) {
            return false;
        }
        const P2 from = into.a;
        into = Curve2::line(from + u * std::min({0.0, s0, s1}), from + u * std::max({len, s0, s1}));
        return true;
    }
    if (c.type == Curve2::Type::Arc) {
        if (into.isCircle() || c.isCircle() || sketch::length(c.center - into.center) > tol ||
            std::abs(c.radius - into.radius) > tol) {
            return false;
        }
        const bool after = sketch::length(into.b - c.a) <= tol, before = sketch::length(c.b - into.a) <= tol;
        if (!after && !before) {
            return false;
        }
        const double sweep = into.sweep + c.sweep;
        into = Curve2::arc(into.center, into.radius, after ? into.start : c.start, after && before ? kTwoPi : sweep);
        return true;
    }
    const auto append = [](std::vector<P2> a, const std::vector<P2>& b) {
        a.insert(a.end(), b.begin() + 1, b.end());
        return Curve2::polyline(std::move(a));
    };
    const std::vector<P2> back(c.points.rbegin(), c.points.rend());
    if (sketch::length(into.b - c.a) <= tol) {
        into = append(into.points, c.points);
    } else if (sketch::length(into.b - c.b) <= tol) {
        into = append(into.points, back);
    } else if (sketch::length(into.a - c.b) <= tol) {
        into = append(c.points, into.points);
    } else if (sketch::length(into.a - c.a) <= tol) {
        into = append(back, into.points);
    } else {
        return false;
    }
    return true;
}

} // namespace

void joinPieces(std::vector<ViewLine>& lines, double tolerance) {
    std::unordered_map<size_t, std::vector<size_t>> groups; // by source and kind
    const TopTools_ShapeMapHasher hash;
    for (size_t i = 0; i < lines.size(); ++i) {
        const TopoDS_Shape source = lines[i].edge.IsNull() ? TopoDS_Shape(lines[i].face) : TopoDS_Shape(lines[i].edge);
        if (!source.IsNull()) {
            groups[hash(source) * 8 + static_cast<size_t>(lines[i].kind)].push_back(i);
        }
    }
    std::vector<char> gone(lines.size(), 0);
    for (auto& [key, members] : groups) {
        if (members.size() > 400) {
            continue; // an edge in crumbs: not worth the time
        }
        for (size_t i = 0; i < members.size(); ++i) {
            ViewLine& a = lines[members[i]];
            for (size_t j = i + 1; j < members.size();) {
                const ViewLine& b = lines[members[j]];
                if (a.kind == b.kind && a.edge.IsSame(b.edge) && a.face.IsSame(b.face) && join(a.curve, b.curve, tolerance)) {
                    gone[members[j]] = 1;
                    members.erase(members.begin() + j);
                    j = i + 1; // longer now: it may meet ones passed over before
                } else {
                    ++j;
                }
            }
        }
    }
    size_t n = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!gone[i]) {
            if (n != i) {
                lines[n] = std::move(lines[i]);
            }
            ++n;
        }
    }
    lines.resize(n);
}

void sharpen(ViewLine& line, const ViewAxes& axes) {
    if (line.edge.IsNull() || line.curve.type != Curve2::Type::Polyline || line.curve.points.size() < 2) {
        return;
    }
    const GeomAbs_CurveType type = BRepAdaptor_Curve(line.edge).GetType();
    if (type != GeomAbs_Line && type != GeomAbs_Circle) {
        return;
    }
    const std::optional<Curve2> edge = projectEdge(line.edge, axes, 1e-3);
    if (!edge) {
        return;
    }
    const P2 a = line.curve.points.front(), b = line.curve.points.back();
    if (edge->type == Curve2::Type::Line) {
        P2 p, q;
        distanceTo(*edge, a, &p);
        distanceTo(*edge, b, &q);
        if (sketch::length(q - p) > 0.5 * sketch::length(b - a)) {
            line.curve = Curve2::line(p, q);
        }
    } else if (edge->type == Curve2::Type::Arc) {
        const auto angle = [&edge](P2 p) { return std::atan2(p.y - edge->center.y, p.x - edge->center.x); };
        double turned = 0.0;
        for (size_t i = 1; i < line.curve.points.size(); ++i) {
            turned += std::remainder(angle(line.curve.points[i]) - angle(line.curve.points[i - 1]), 2.0 * std::numbers::pi);
        }
        if (std::abs(turned) > 2.0 * std::numbers::pi - 1e-3) {
            line.curve = Curve2::circle(edge->center, edge->radius);
        } else if (std::abs(turned) > 1e-6) {
            line.curve = Curve2::arc(edge->center, edge->radius, angle(turned > 0.0 ? a : b), std::abs(turned));
        }
    }
}

void joinChains(std::vector<ViewLine>& lines, double tolerance) {
    // The ends in a hash of places: a chain goes on where exactly two ends of one kind meet.
    using Key = std::tuple<int, long long, long long>;
    const auto key = [tolerance](LineKind kind, P2 p) {
        return Key{static_cast<int>(kind), std::llround(p.x / (4.0 * tolerance)), std::llround(p.y / (4.0 * tolerance))};
    };
    std::map<Key, std::vector<int>> ends;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        ends[key(lines[i].kind, lines[i].curve.a)].push_back(i);
        ends[key(lines[i].kind, lines[i].curve.b)].push_back(i);
    }
    std::vector<char> used(lines.size(), 0);
    std::vector<ViewLine> out;
    // Goes on from `end` of chain `points` while the direction turns only a little.
    const auto extend = [&](std::vector<P2>& points, LineKind kind) {
        for (;;) {
            const P2 p = points.back();
            const auto it = ends.find(key(kind, p));
            int next = -1, count = 0;
            if (it != ends.end()) {
                for (int i : it->second) {
                    if (!used[i]) {
                        next = i;
                        ++count;
                    }
                }
            }
            if (count != 1) {
                return;
            }
            const Curve2& c = lines[next].curve;
            const P2 q = sketch::length(c.a - p) < sketch::length(c.b - p) ? c.b : c.a;
            const P2 before = sketch::normalized(p - points[points.size() - 2]), after = sketch::normalized(q - p);
            if (sketch::dot(before, after) < 0.8) {
                return; // a corner
            }
            used[next] = 1;
            points.push_back(q);
        }
    };
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        if (used[i]) {
            continue;
        }
        used[i] = 1;
        std::vector<P2> points{lines[i].curve.a, lines[i].curve.b};
        extend(points, lines[i].kind);
        std::reverse(points.begin(), points.end());
        extend(points, lines[i].kind);
        ViewLine line = lines[i];
        line.curve = points.size() > 2 ? simplified(std::move(points), 10.0 * tolerance) : lines[i].curve;
        out.push_back(std::move(line));
    }
    lines = std::move(out);
}

} // namespace bl::drawing
