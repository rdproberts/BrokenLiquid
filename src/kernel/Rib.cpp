#include "kernel/RibDome.h"

#include "kernel/Features.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Lin.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::kernel {
namespace {

struct Wall {
    TopoDS_Wire path;
    gp_Pnt start, end;
    gp_Dir grow;
    double low, high, reach;
    std::string key;
    std::vector<std::string> curves;
};

// The two ends of a web must run along walls. Their common depth limits the web
// even if the gap is open at the bottom.
double wallDepth(const gp_Pnt& p, const gp_Dir& intoGap, const Wall& w,
                 const std::vector<const NamedShape*>& bodies) {
    const auto line = BRepBuilderAPI_MakeEdge(p, p.Translated(gp_Vec(w.grow) * w.reach)).Edge();
    double depth = 0;
    for (const auto* b : bodies) {
        BRepAlgoAPI_Common overlap(line, b->shape);
        if (!overlap.IsDone()) {
            continue;
        }
        for (TopExp_Explorer it(overlap.Shape(), TopAbs_EDGE); it.More(); it.Next()) {
            const auto& edge = TopoDS::Edge(it.Current());
            const double a = p.Distance(BRep_Tool::Pnt(TopExp::FirstVertex(edge)));
            const double z = p.Distance(BRep_Tool::Pnt(TopExp::LastVertex(edge)));
            if (std::min(a, z) < 1e-6) {
                // A line along the top of a solid block also touches it at both
                // ends. At a wall there is material only on the outside of the gap.
                const double step = std::min(1e-4, std::max(a, z) / 4);
                const gp_Pnt probe = p.Translated(gp_Vec(w.grow) * step);
                BRepClass3d_SolidClassifier solid(b->shape);
                solid.Perform(probe.Translated(gp_Vec(intoGap) * step), 1e-7);
                if (solid.State() != TopAbs_OUT) {
                    continue;
                }
                solid.Perform(probe.Translated(gp_Vec(intoGap) * -step), 1e-7);
                if (solid.State() == TopAbs_IN) {
                    depth = std::max({depth, a, z});
                }
            }
        }
    }
    return depth;
}

// How far to run an end on so that the whole width of the wall meets the body, not just its middle line.
// None where the end is in the open, or the body square to it.
double runIn(const gp_Pnt& end, const gp_Dir& out, const Wall& w, const gp_Dir& across, double slope,
             const std::vector<const NamedShape*>& bodies) {
    const double limit = 20 * (w.high - w.low), step = 1e-4;
    double furthest = 0;
    for (const auto* b : bodies) {
        BRepClass3d_SolidClassifier solid(b->shape);
        const gp_Pnt start = end.Translated(gp_Vec(w.grow) * step);
        solid.Perform(start.Translated(gp_Vec(out) * step), 1e-7);
        if (solid.State() != TopAbs_IN) {
            continue;
        }
        solid.Perform(start.Translated(gp_Vec(out) * -step), 1e-7);
        if (solid.State() == TopAbs_IN) {
            continue; // already inside
        }
        IntCurvesFace_ShapeIntersector ray;
        ray.Load(b->shape, 1e-7);
        for (const double depth : {step, 0.5 * w.reach, w.reach - step}) {
            for (const double side : {w.low - slope * depth, w.high + slope * depth}) {
                const gp_Pnt from = end.Translated(gp_Vec(across) * side + gp_Vec(w.grow) * depth);
                ray.Perform(gp_Lin(from, out), -step, limit);
                double first = limit;
                for (int i = 1; ray.IsDone() && i <= ray.NbPnt(); ++i) {
                    first = std::min(first, ray.WParameter(i));
                }
                if (first < limit) {
                    furthest = std::max(furthest, first);
                }
            }
        }
    }
    return furthest > 1e-6 ? furthest * 1.01 + 1e-3 : 0;
}

// Close the open outline well beyond the body, then give it thickness across the sketch.
NamedShape inPlane(const Wall& w, const gp_Dir& axis, double angle, std::string& error) {
    const gp_Vec move = gp_Vec(w.grow) * w.reach;
    const auto a = w.start.Translated(move), b = w.end.Translated(move);
    BRepBuilderAPI_MakeWire loop(w.path);
    loop.Add(BRepBuilderAPI_MakeEdge(w.end, b));
    loop.Add(BRepBuilderAPI_MakeEdge(b, a));
    loop.Add(BRepBuilderAPI_MakeEdge(a, w.start));
    const TopoDS_Face face = BRepBuilderAPI_MakeFace(loop.Wire(), true);
    if (!BRepCheck_Analyzer(face).IsValid()) {
        error = "The outline folds back on itself. Change the sketch or growth direction.";
        return {};
    }
    BRepPrimAPI_MakePrism prism(face, gp_Vec(axis) * (w.high - w.low), true);
    NamedShape result;
    result.shape = prism.Shape();
    result.add(TopoDS::Face(prism.FirstShape()), w.key + "/First");
    result.add(TopoDS::Face(prism.LastShape()), w.key + "/Second");
    auto roles = w.curves;
    roles.insert(roles.end(), {"Finish", "Far", "Start"});
    size_t i = 0;
    for (BRepTools_WireExplorer it(loop.Wire()); it.More(); it.Next()) {
        const auto& role = roles.at(i++);
        for (const auto& side : prism.Generated(it.Current())) {
            result.add(TopoDS::Face(side), w.key + "/" + role);
        }
    }
    orientAsInShape(result);
    if (angle == 0) {
        return result;
    }
    return draft(result, {result.faces[0].first, result.faces[1].first}, gp_Pln(w.start, w.grow),
                 w.grow, -angle, w.key, &error);
}

// Sweep the trapezium along the open path. A fixed binormal keeps the wall upright
// around arcs. At a corner the two stretches meet at a mitre.
NamedShape normalToPlane(const Wall& w, const gp_Dir& axis, double slope) {
    BRepTools_WireExplorer first(w.path);
    BRepAdaptor_Curve curve(first.Current());
    const bool reversed = first.Current().Orientation() == TopAbs_REVERSED;
    gp_Pnt p;
    gp_Vec tangent;
    curve.D1(reversed ? curve.LastParameter() : curve.FirstParameter(), p, tangent);
    if (reversed) {
        tangent.Reverse();
    }
    const auto across = gp_Vec(axis).Crossed(tangent).Normalized();
    const auto point = [&](double offset, double depth) {
        return p.Translated(across * offset + gp_Vec(w.grow) * depth);
    };
    const gp_Pnt corners[] = {point(w.low, 0), point(w.high, 0), point(w.high + slope * w.reach, w.reach),
                              point(w.low - slope * w.reach, w.reach)};
    BRepBuilderAPI_MakeWire section;
    for (int i = 0; i < 4; ++i) {
        section.Add(BRepBuilderAPI_MakeEdge(corners[i], corners[(i + 1) % 4]));
    }
    BRepOffsetAPI_MakePipeShell sweep(w.path);
    sweep.SetMode(axis);
    sweep.SetTransitionMode(BRepBuilderAPI_RightCorner);
    sweep.Add(section.Wire());
    sweep.Build();
    if (!sweep.IsDone() || !sweep.MakeSolid()) {
        return {};
    }
    NamedShape result;
    result.shape = sweep.Shape();
    result.add(TopoDS::Face(sweep.FirstShape()), w.key + "/Start");
    result.add(TopoDS::Face(sweep.LastShape()), w.key + "/Finish");
    const char* roles[] = {"Crest", "Second", "Far", "First"};
    int i = 0;
    for (BRepTools_WireExplorer it(section.Wire()); it.More(); it.Next()) {
        const std::string role = roles[i++];
        const auto sides = sweep.Generated(it.Current());
        for (const auto& side : sides) {
            if (side.ShapeType() != TopAbs_FACE) {
                continue;
            }
            size_t j = 0;
            for (BRepTools_WireExplorer edge(w.path); edge.More(); edge.Next(), ++j) {
                const auto& faces = sweep.Generated(edge.Current());
                if (std::any_of(faces.begin(), faces.end(), [&](const auto& f) { return f.IsSame(side); })) {
                    result.add(TopoDS::Face(side), w.key + "/" + role + "/" + w.curves.at(j));
                    break;
                }
            }
        }
    }
    orientAsInShape(result);
    return result;
}

} // namespace

NamedShape rib(const sketch::Sketch& sketch, const gp_Ax3& plane, const RibSizes& sizes,
               const std::vector<const NamedShape*>& bodies, const std::string& key, std::string& error) {
    const auto fail = [&](const char* why) {
        error = why;
        return NamedShape{};
    };
    if (!(sizes.thickness > 1e-6 && sizes.thickness <= kModelLimit)) {
        return fail("Enter a positive wall thickness up to 1 km.");
    }
    if (!(sizes.draft >= 0 && sizes.draft < 89)) {
        return fail("Use a draft angle from 0 to less than 89 degrees.");
    }
    if (bodies.empty()) {
        return fail("Make a body for the wall to meet first.");
    }
    for (const auto& c : sketch.curves()) {
        if (!c.construction && c.type != sketch::CurveType::Line && c.type != sketch::CurveType::Arc) {
            return fail("Use an open chain of lines and arcs.");
        }
    }
    Wall w;
    w.key = key;
    w.low = sizes.side == RibSide::First ? -sizes.thickness
            : sizes.side == RibSide::Both ? -sizes.thickness / 2 : 0;
    w.high = w.low + sizes.thickness;
    const auto axis = plane.Direction();
    auto base = plane;
    if (!sizes.normal) {
        base.Translate(gp_Vec(axis) * w.low);
    }
    w.path = pathWire(sketch, base, &error);
    if (w.path.IsNull() || w.path.Closed()) {
        return fail("Choose one open chain of joined lines and arcs.");
    }
    TopoDS_Vertex start, end;
    TopExp::Vertices(w.path, start, end);
    w.start = BRep_Tool::Pnt(start);
    w.end = BRep_Tool::Pnt(end);
    if (w.start.Distance(w.end) < 1e-6) {
        return fail("Open the sketch at one end.");
    }
    w.grow = sizes.normal ? axis : gp_Dir(gp_Vec(w.start, w.end).Crossed(gp_Vec(axis)));
    if (sizes.reverse) {
        w.grow.Reverse();
    }
    // A wire can reorder or reverse the curves. Match their ends on the sketch plane.
    const auto at = [&](sketch::Id id) {
        const auto* p = sketch.point(id);
        return base.Location().Translated(gp_Vec(base.XDirection()) * p->x + gp_Vec(base.YDirection()) * p->y);
    };
    for (BRepTools_WireExplorer it(w.path); it.More(); it.Next()) {
        const auto a = BRep_Tool::Pnt(TopExp::FirstVertex(it.Current()));
        const auto b = BRep_Tool::Pnt(TopExp::LastVertex(it.Current()));
        for (const auto& c : sketch.curves()) {
            if (c.construction || !sketch.point(c.p1) || !sketch.point(c.p2)) {
                continue;
            }
            const auto x = at(c.p1), y = at(c.p2);
            if ((a.IsEqual(x, 1e-6) && b.IsEqual(y, 1e-6)) || (a.IsEqual(y, 1e-6) && b.IsEqual(x, 1e-6))) {
                w.curves.push_back("Curve(" + std::to_string(c.id) + ")");
                break;
            }
        }
    }
    Bnd_Box bounds;
    bounds.Add(w.start);
    for (const auto* b : bodies) {
        BRepBndLib::Add(b->shape, bounds);
    }
    w.reach = std::sqrt(bounds.SquareExtent()) + 1;
    if (sizes.web) {
        const gp_Vec shift = gp_Vec(axis) * (sizes.normal ? 0 : -w.low);
        const gp_Dir across(gp_Vec(w.start, w.end));
        w.reach = std::min(wallDepth(w.start.Translated(shift), across, w, bodies),
                           wallDepth(w.end.Translated(shift), across.Reversed(), w, bodies));
        if (w.reach <= 1e-6) {
            return fail("Place the two ends of the web on the walls of the gap.");
        }
    }
    const double slope = std::tan(sizes.draft * std::numbers::pi / 180);
    // The way each end points, and the wall run on that way where the body stands at a slant to it.
    {
        TopoDS_Edge ends[2];
        for (BRepTools_WireExplorer it(w.path); it.More(); it.Next()) {
            if (ends[0].IsNull()) {
                ends[0] = it.Current();
            }
            ends[1] = it.Current();
        }
        TopoDS_Edge more[2];
        for (int i : {0, 1}) {
            const BRepAdaptor_Curve curve(ends[i]);
            const gp_Pnt at = i ? w.end : w.start;
            const bool last = curve.Value(curve.LastParameter()).Distance(at) < curve.Value(curve.FirstParameter()).Distance(at);
            gp_Pnt p;
            gp_Vec d;
            curve.D1(last ? curve.LastParameter() : curve.FirstParameter(), p, d);
            const gp_Dir out(last ? d : -d);
            // Offsets of the section are measured across the path, which the end may run against.
            const gp_Dir across = sizes.normal ? gp_Dir(axis.Crossed(i ? out : out.Reversed())) : axis;
            Wall sized = w;
            if (!sizes.normal) {
                sized.high -= w.low;
                sized.low = 0;
            }
            if (!sizes.web && !sizes.normal) {
                sized.reach = std::min(w.reach, 0.5 * sizes.thickness);
            } else if (!sizes.web) {
                sized.reach = sizes.thickness;
            }
            const double run = runIn(at, out, sized, across, slope, bodies);
            if (run > 0) {
                const gp_Pnt tip = at.Translated(run * gp_Vec(out));
                more[i] = i ? BRepBuilderAPI_MakeEdge(at, tip).Edge() : BRepBuilderAPI_MakeEdge(tip, at).Edge();
                (i ? w.end : w.start) = tip;
            }
        }
        if (!more[0].IsNull() || !more[1].IsNull()) {
            BRepBuilderAPI_MakeWire path;
            if (!more[0].IsNull()) {
                path.Add(more[0]);
                w.curves.insert(w.curves.begin(), w.curves.front());
            }
            for (BRepTools_WireExplorer it(w.path); it.More(); it.Next()) {
                path.Add(it.Current());
            }
            if (!more[1].IsNull()) {
                path.Add(more[1]);
                w.curves.push_back(w.curves.back());
            }
            if (path.IsDone()) {
                w.path = path.Wire();
            }
        }
    }
    NamedShape wall = sizes.normal ? normalToPlane(w, axis, slope) : inPlane(w, axis, sizes.draft, error);
    if (wall.isNull() || !BRepCheck_Analyzer(wall.shape).IsValid()) {
        return fail("The wall folds over. Reduce the thickness or draft, or change the sketch.");
    }
    // The cut leaves a piece on either side of each support. Keep only the one bearing
    // the sketch, and refuse it if any of its far end ran past all the bodies.
    for (const auto* body : bodies) {
        if (touches(body->shape, wall.shape)) {
            wall = cut(wall, *body, &error);
            if (wall.isNull()) {
                return {};
            }
        }
    }
    for (TopExp_Explorer it(wall.shape, TopAbs_SOLID); it.More(); it.Next()) {
        NamedShape piece;
        piece.shape = it.Current();
        bool crest = false, far = false;
        for (TopExp_Explorer f(piece.shape, TopAbs_FACE); f.More(); f.Next()) {
            for (const auto& name : wall.namesOf(f.Current())) {
                if (!name.starts_with(key + "/")) {
                    continue;
                }
                piece.add(TopoDS::Face(f.Current()), name);
                crest |= name.starts_with(key + (sizes.normal ? "/Crest/" : "/Curve("));
                far |= name.starts_with(key + "/Far");
            }
        }
        if (crest && (!far || sizes.web)) {
            return piece;
        }
    }
    return fail("The wall must reach the body across its width. Reverse the direction or move the sketch.");
}

} // namespace bl::kernel
