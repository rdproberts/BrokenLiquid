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

// A Fix relation holds the curve where it is now.
bool hold(Sketch& s, const Curve& curve) {
    for (auto& c : s.constraints()) {
        if (c.type == ConstraintType::Fix && c.refs.size() == 1 && c.refs.front() == curve.id) {
            c.anchor.clear();
            for (const Id id : pointsOf(curve)) {
                const P2 p = pointOf(s, id);
                c.anchor.push_back(p.x);
                c.anchor.push_back(p.y);
            }
            if (curve.type == CurveType::Circle) {
                c.anchor.push_back(curve.radius);
            }
            return true;
        }
    }
    return false;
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
    for (size_t i = 0; i < before.size(); ++i) {
        Point* p = s.point(before[i]);
        const Point* q = other.point(after[i]);
        if (!p || !q) {
            return false;
        }
        p->x = q->x;
        p->y = q->y;
    }
    if (curve->type == CurveType::Circle) {
        curve->radius = next->radius;
    }
    return hold(s, *curve);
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
            // A linked outline can keep just one edge of the offset chain live.
            same = !ref.curves[i] || update(result, ref.curves[i], scratch, ids[i]);
        }
        curves = ref.curves;
        if (!same && std::ranges::find(ref.curves, 0) != ref.curves.end()) {
            return QObject::tr("The offset chain has changed. Pick its edges again.");
        }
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

void closeCorners(Sketch& now, const Sketch& before) {
    constexpr double kTogether = 1e-6;
    struct End {
        P2 at;
        const Curve* curve;
        bool second; // p2, not p1
    };
    std::vector<End> ends;
    for (const Curve& c : before.curves()) {
        if (!c.construction && (c.type == CurveType::Line || c.type == CurveType::Arc)) {
            ends.push_back({pointOf(before, c.p1), &c, false});
            ends.push_back({pointOf(before, c.p2), &c, true});
        }
    }
    std::ranges::sort(ends, {}, [](const End& e) { return e.at.x; });
    const auto joined = [&](const Curve& curve, bool second) -> const End* {
        const P2 p = pointOf(before, second ? curve.p2 : curve.p1);
        for (auto it = std::ranges::lower_bound(ends, p.x - kTogether, {}, [](const End& e) { return e.at.x; });
             it != ends.end() && it->at.x <= p.x + kTogether; ++it) {
            if (it->curve->id != curve.id && length(it->at - p) < kTogether) {
                return &*it;
            }
        }
        return nullptr;
    };
    const auto idOf = [](const Curve& c, bool second) { return second ? c.p2 : c.p1; };
    const auto put = [&now](Id id, P2 at) {
        Point* p = now.point(id);
        p->x = at.x;
        p->y = at.y;
    };
    for (const Curve& one : before.curves()) {
        if (one.construction || one.type != CurveType::Line) {
            continue;
        }
        for (const bool end : {false, true}) {
            const End* next = joined(one, end);
            const End* round = nullptr;
            if (next && next->curve->type == CurveType::Arc) {
                round = next;
                next = joined(*round->curve, !round->second);
            }
            if (!next || next->curve->type != CurveType::Line || next->curve->id <= one.id) {
                continue; // each corner once
            }
            const Curve* a = now.curve(one.id);
            const Curve* b = now.curve(next->curve->id);
            const Curve* arc = round ? now.curve(round->curve->id) : nullptr;
            if (!a || !b || a->type != CurveType::Line || b->type != CurveType::Line ||
                (round && (!arc || arc->type != CurveType::Arc))) {
                continue;
            }
            const auto apart = [&](const Curve& x, bool xEnd, const Curve& y, bool yEnd) {
                return length(pointOf(now, idOf(x, xEnd)) - pointOf(now, idOf(y, yEnd))) > kTogether;
            };
            if (arc ? !apart(*a, end, *arc, round->second) && !apart(*arc, !round->second, *b, next->second)
                    : !apart(*a, end, *b, next->second)) {
                continue;
            }
            const P2 p = pointOf(now, a->p1), q = pointOf(now, b->p1);
            const P2 u = normalized(pointOf(now, a->p2) - p), v = normalized(pointOf(now, b->p2) - q);
            if (std::abs(cross(u, v)) < 1e-6) {
                continue;
            }
            // How far the middle of the rounding is to the left of each line. Without one it is the corner itself.
            double fromA = 0.0, fromB = 0.0;
            if (arc) {
                const auto off = [&](const Curve& line) {
                    const P2 start = pointOf(before, line.p1);
                    return cross(normalized(pointOf(before, line.p2) - start), pointOf(before, round->curve->center) - start);
                };
                const double was = length(pointOf(before, round->curve->p1) - pointOf(before, round->curve->center));
                const double radius = length(pointOf(now, arc->p1) - pointOf(now, arc->center));
                fromA = off(one), fromB = off(*next->curve);
                if (std::abs(std::abs(fromA) - was) > 1e-4 || std::abs(std::abs(fromB) - was) > 1e-4) {
                    continue; // an arc that does not run into both lines smoothly
                }
                fromA = std::copysign(radius, fromA), fromB = std::copysign(radius, fromB);
            }
            const P2 shifted = p + perpendicular(u) * fromA;
            const double along = (fromB - cross(v, shifted - q)) / cross(v, u);
            const P2 middle = shifted + u * along;
            const P2 onA = p + u * along, onB = middle - perpendicular(v) * fromB;
            const auto runs = [&](const Curve& line, bool moved, P2 to, P2 way) {
                const P2 other = pointOf(now, idOf(line, !moved));
                return dot(moved ? to - other : other - to, way) > kTogether;
            };
            if (!runs(*a, end, onA, u) || !runs(*b, next->second, onB, v)) {
                continue; // one of them would be gone: the outline says that it is open
            }
            put(idOf(*a, end), onA);
            put(idOf(*b, next->second), onB);
            hold(now, *a);
            hold(now, *b);
            if (arc) {
                put(arc->center, middle);
                put(idOf(*arc, round->second), onA);
                put(idOf(*arc, !round->second), onB);
                hold(now, *arc);
            }
        }
    }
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
