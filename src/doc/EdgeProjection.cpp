#include "doc/EdgeProjection.h"

#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>
#include <gp_Elips.hxx>

#include <QObject>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::doc {
using namespace bl::sketch;

int convertEdge(Sketch& s, const gp_Ax3& a, const TopoDS_Edge& edge, double pixel) {
    constexpr double kPi = std::numbers::pi;
    auto flat = [&a](const gp_Pnt& p) {
        const gp_Vec d(a.Location(), p);
        return P2{d.Dot(gp_Vec(a.XDirection())), d.Dot(gp_Vec(a.YDirection()))};
    };
    auto fix = [&s](Id id) { s.addRelation(ConstraintType::Fix, {id}); };
    BRepAdaptor_Curve c(edge);
    const double f = c.FirstParameter(), l = c.LastParameter();
    if (c.GetType() == GeomAbs_Line) {
        const P2 p = flat(c.Value(f)), q = flat(c.Value(l));
        if (length(q - p) < 1e-9) {
            return 0;
        }
        fix(s.addLine(p.x, p.y, q.x, q.y));
        return 1;
    }
    if (c.GetType() == GeomAbs_Circle && c.Circle().Axis().Direction().IsParallel(a.Direction(), 1e-6)) {
        const gp_Circ circle = c.Circle();
        const P2 center = flat(circle.Location());
        if (std::abs(l - f - 2.0 * kPi) < 1e-9 || BRep_Tool::IsClosed(edge)) {
            fix(s.addCircle(center.x, center.y, circle.Radius()));
            return 1;
        }
        const P2 p = flat(c.Value(f)), q = flat(c.Value(l)), m = flat(c.Value(0.5 * (f + l)));
        auto angle = [&center](P2 x) { return std::atan2(x.y - center.y, x.x - center.x); };
        auto wrap = [](double x) { return std::fmod(std::fmod(x, 2.0 * kPi) + 2.0 * kPi, 2.0 * kPi); };
        const bool ccw = wrap(angle(m) - angle(p)) < wrap(angle(q) - angle(p)); // p to q the short way round passes m
        fix(ccw ? s.addArc(center.x, center.y, p.x, p.y, q.x, q.y) : s.addArc(center.x, center.y, q.x, q.y, p.x, p.y));
        return 1;
    }
    // Circles seen at an angle and ellipses: ellipses (a slanted view of one is one), unless seen
    // edge on.
    if (c.GetType() == GeomAbs_Circle || c.GetType() == GeomAbs_Ellipse) {
        const bool round = c.GetType() == GeomAbs_Circle;
        const gp_Ax2 axes = round ? c.Circle().Position() : c.Ellipse().Position();
        const double ru = round ? c.Circle().Radius() : c.Ellipse().MajorRadius();
        const double rv = round ? c.Circle().Radius() : c.Ellipse().MinorRadius();
        const P2 center = flat(axes.Location());
        const P2 u = flat(axes.Location().Translated(gp_Vec(axes.XDirection()) * ru)) - center;
        const P2 v = flat(axes.Location().Translated(gp_Vec(axes.YDirection()) * rv)) - center;
        const bool closed = std::abs(l - f - 2.0 * kPi) < 1e-9 || BRep_Tool::IsClosed(edge);
        if (const Id id = addEllipseThrough(s, center, u, v, closed ? 0.0 : f, closed ? 2.0 * kPi : l)) {
            fix(id);
            return 1;
        }
    }
    // Anything else (splines, circles and ellipses seen edge on): a polyline close to it.
    GCPnts_QuasiUniformDeflection points(c, 0.02 * std::max(1.0, pixel * 20.0));
    if (!points.IsDone() || points.NbPoints() < 2) {
        return 0;
    }
    int added = 0;
    P2 previous = flat(points.Value(1));
    for (int i = 2; i <= points.NbPoints(); ++i) {
        const P2 next = flat(points.Value(i));
        if (length(next - previous) > 1e-9) {
            fix(s.addLine(previous.x, previous.y, next.x, next.y));
            ++added;
            previous = next;
        }
    }
    return added;
}

namespace {

std::vector<Id> addProjection(Sketch& s, const gp_Ax3& plane, const std::vector<TopoDS_Edge>& edges,
                              double offsetDistance) {
    const auto begin = s.curves().size();
    for (const auto& edge : edges) {
        if (!convertEdge(s, plane, edge, 0)) {
            return {};
        }
    }
    std::vector<Id> ids;
    for (size_t i = begin; i < s.curves().size(); ++i) {
        ids.push_back(s.curves()[i].id);
    }
    if (offsetDistance == 0) {
        return ids;
    }
    // Keep just the offset chain. It is held by the external reference.
    const auto shifted = offset(s, ids, offsetDistance, false);
    for (Id id : ids) {
        s.remove(id);
    }
    for (Id id : shifted) {
        s.addRelation(ConstraintType::Fix, {id});
    }
    return shifted;
}

bool update(Sketch& s, Id id, const Sketch& other, Id from) {
    Curve* curve = s.curve(id);
    const Curve* next = other.curve(from);
    if (!curve || !next || curve->type != next->type) {
        return false;
    }
    const auto before = pointsOf(*curve), after = pointsOf(*next);
    if (before.size() != after.size()) {
        return false;
    }
    std::vector<double> anchor;
    for (size_t i = 0; i < before.size(); ++i) {
        Point* p = s.point(before[i]);
        const Point* q = other.point(after[i]);
        if (!p || !q) {
            return false;
        }
        p->x = q->x;
        p->y = q->y;
        anchor.push_back(p->x);
        anchor.push_back(p->y);
    }
    if (curve->type == CurveType::Circle) {
        curve->radius = next->radius;
        anchor.push_back(curve->radius);
    }
    for (auto& c : s.constraints()) {
        if (c.type == ConstraintType::Fix && c.refs.size() == 1 && c.refs.front() == id) {
            c.anchor = std::move(anchor);
            return true;
        }
    }
    return false;
}

} // namespace

QString projectEdges(SketchFeature& target, ExternalReference& ref, const std::vector<TopoDS_Edge>& edges,
                     const std::vector<kernel::EdgeRef>& now) {
    const QString impossible = QObject::tr("The edges cannot be projected here. Check the direction and offset.");
    Sketch result = target.sketch;
    std::vector<int> curves;
    const bool lost = std::ranges::any_of(edges, [](const TopoDS_Edge& e) { return e.IsNull(); });
    const bool single = ref.offset == 0 && ref.curves.size() == ref.edges.size(); // a curve for every edge
    if (ref.curves.empty()) {
        curves = addProjection(result, target.plane, edges, ref.offset);
        if (curves.empty()) {
            return impossible;
        }
    } else if (single) {
        std::vector<bool> used(ref.edges.size(), false);
        for (size_t i = 0; i < edges.size(); ++i) {
            // The curve it had: that of its name, or in its place if none has it.
            size_t old = ref.edges.size();
            for (size_t j = 0; j < ref.edges.size() && old == ref.edges.size(); ++j) {
                if (!used[j] && ref.edges[j] == now[i]) {
                    old = j;
                }
            }
            for (size_t j = 0; j < ref.edges.size() && old == ref.edges.size(); ++j) {
                if (!used[j] && ref.edges[j].name() == now[i].name()) {
                    old = j;
                }
            }
            if (old < used.size()) {
                used[old] = true;
                if (edges[i].IsNull() || !result.curve(ref.curves[old])) {
                    curves.push_back(result.curve(ref.curves[old]) ? ref.curves[old] : 0);
                    continue;
                }
            } else if (edges[i].IsNull()) {
                continue;
            }
            Sketch scratch;
            const auto made = addProjection(scratch, target.plane, {edges[i]}, 0);
            if (made.size() != 1) {
                return impossible;
            }
            if (old < used.size()) {
                if (update(result, ref.curves[old], scratch, made.front())) {
                    curves.push_back(ref.curves[old]);
                    continue;
                }
                result.remove(ref.curves[old]); // a line that is an arc now
            }
            curves.push_back(addProjection(result, target.plane, {edges[i]}, 0).front());
        }
        for (size_t j = 0; j < used.size(); ++j) {
            if (!used[j] && ref.curves[j]) {
                result.remove(ref.curves[j]);
            }
        }
        if (std::ranges::all_of(curves, [](int id) { return id == 0; })) {
            return QObject::tr("The projected curves are gone from the sketch. Pick the edges again.");
        }
    } else {
        if (lost) {
            return QObject::tr("A projected edge is missing. Pick the edges again.");
        }
        Sketch scratch;
        const auto ids = addProjection(scratch, target.plane, edges, ref.offset);
        if (ids.empty()) {
            return impossible;
        }
        bool same = ids.size() == ref.curves.size();
        for (size_t i = 0; same && i < ids.size(); ++i) {
            same = update(result, ref.curves[i], scratch, ids[i]);
        }
        curves = ref.curves;
        if (!same) { // other curves than before: all of them anew
            result = target.sketch;
            for (const int id : ref.curves) {
                result.remove(id);
            }
            curves = addProjection(result, target.plane, edges, ref.offset);
        }
    }
    const auto solved = sketch::solve(result);
    if (!solved.converged) {
        return QObject::tr("The projected edges conflict with sketch dimensions or relations.");
    }
    target.sketch = std::move(result);
    target.status = solved.status;
    ref.curves = std::move(curves);
    ref.edges = now;
    return lost ? QObject::tr("A projected edge is missing: its curve stays where it was. Pick the edges again.") : QString();
}

sketch::Sketch outlineOf(const TopoDS_Face& face) {
    Sketch out;
    const auto plane = kernel::planeOfFace(face);
    if (!plane) {
        return out;
    }
    // Seen from outside, as it is cut.
    const gp_Dir normal = plane->Axis().Direction();
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(face, TopAbs_EDGE, edges);
    gp_Ax3 axes = kernel::sketchAxesOnFace(*plane);
    double longest = 0.0;
    for (const TopoDS_Shape& e : edges) {
        const BRepAdaptor_Curve c(TopoDS::Edge(e));
        if (c.GetType() != GeomAbs_Line) {
            continue;
        }
        const gp_Pnt a = c.Value(c.FirstParameter()), b = c.Value(c.LastParameter());
        const double l = a.Distance(b);
        // Of two as long, the one running along an axis of the part, then the first.
        if (l > longest * (1.0 + 1e-6) + 1e-9) {
            longest = l;
            gp_Dir x(gp_Vec(a, b));
            if (x.Dot(axes.XDirection()) < -1e-9 || (std::abs(x.Dot(axes.XDirection())) <= 1e-9 && x.Dot(axes.YDirection()) < 0.0)) {
                x.Reverse();
            }
            axes = gp_Ax3(a, normal, x);
        }
    }
    // Its lower left corner in the origin.
    gp_Trsf flat;
    flat.SetTransformation(axes);
    Bnd_Box box;
    BRepBndLib::AddOptimal(face.Moved(TopLoc_Location(flat)), box, false, false);
    if (!box.IsVoid()) {
        axes.SetLocation(axes.Location().Translated(gp_Vec(axes.XDirection()) * box.CornerMin().X() + gp_Vec(axes.YDirection()) * box.CornerMin().Y()));
    }
    for (const TopoDS_Shape& e : edges) {
        const TopoDS_Edge edge = TopoDS::Edge(e);
        if (!BRep_Tool::Degenerated(edge)) {
            convertEdge(out, axes, edge, 0);
        }
    }
    return out;
}

} // namespace bl::doc
