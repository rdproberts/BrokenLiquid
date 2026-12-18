#include "doc/EdgeProjection.h"

#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <gp_Circ.hxx>
#include <gp_Elips.hxx>

#include <QObject>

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

QString projectEdges(SketchFeature& target, ExternalReference& ref, const std::vector<TopoDS_Edge>& edges) {
    Sketch result = target.sketch;
    Sketch scratch;
    const auto ids = addProjection(ref.curves.empty() ? result : scratch, target.plane, edges, ref.offset);
    if (ids.empty()) {
        return QObject::tr("The edges cannot be projected here. Check the direction and offset.");
    }
    if (ref.curves.empty()) {
        ref.curves = ids;
    } else {
        if (ref.curves.size() != ids.size()) {
            return QObject::tr("The projection has changed its number of curves. Pick the edges again.");
        }
        for (size_t i = 0; i < ids.size(); ++i) {
            if (!update(result, ref.curves[i], scratch, ids[i])) {
                return QObject::tr("A projected curve has changed or is gone. Pick the edges again.");
            }
        }
    }
    const auto solved = sketch::solve(result);
    if (!solved.converged) {
        return QObject::tr("The projected edges conflict with sketch dimensions or relations.");
    }
    target.sketch = std::move(result);
    target.status = solved.status;
    return {};
}

} // namespace bl::doc
