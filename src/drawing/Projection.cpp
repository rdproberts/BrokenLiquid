#include "drawing/Projection.h"

#include "drawing/LineWork.h"
#include "kernel/Faults.h"
#include "kernel/Features.h"
#include "kernel/Mesher.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepLib.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <HLRAlgo_Projector.hxx>
#include <HLRBRep_Algo.hxx>
#include <HLRBRep_HLRToShape.hxx>
#include <HLRBRep_PolyAlgo.hxx>
#include <HLRBRep_PolyHLRToShape.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numbers>
#include <string>
#include <utility>

namespace bl::drawing {
namespace {

using ShapeMap = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

// Above this many faces, exact hidden-line removal takes too long to wait for: its time grows with
// about the square of the faces.
constexpr int kExactFaces = 1500;
// Exact lines of freeform faces take a time that grows with the square of their number: seconds for the
// flanks of a thread seen from the side, minutes seen along it.
constexpr int kExactFreeform = 32;

// A curve whose points `map` puts into the view. `facing`: the direction the view looks along, in
// the curve's own space.
template <typename Map>
std::optional<Curve2> curveOf(const TopoDS_Edge& edge, double deflection, double tol, const gp_Dir& facing, Map map) {
    if (BRep_Tool::Degenerated(edge)) {
        return std::nullopt;
    }
    BRepAdaptor_Curve c(edge);
    const double t0 = c.FirstParameter(), t1 = c.LastParameter();
    if (c.GetType() == GeomAbs_Line) {
        const P2 a = map(c.Value(t0)), b = map(c.Value(t1));
        return sketch::length(b - a) > 1e-7 ? std::optional(Curve2::line(a, b)) : std::nullopt;
    }
    if (c.GetType() == GeomAbs_Circle) {
        const gp_Circ circle = c.Circle();
        const double along = circle.Axis().Direction().Dot(facing);
        if (std::abs(along) > 1.0 - 1e-10) {
            const P2 center = map(circle.Location());
            const P2 first = map(c.Value(along > 0.0 ? t0 : t1)); // counter-clockwise from here
            return Curve2::arc(center, circle.Radius(), std::atan2(first.y - center.y, first.x - center.x),
                               std::min(t1 - t0, kTwoPi));
        }
    }
    std::vector<P2> pts;
    GCPnts_QuasiUniformDeflection points(c, deflection);
    if (points.IsDone() && points.NbPoints() >= 3) {
        for (int i = 1; i <= points.NbPoints(); ++i) {
            pts.push_back(map(points.Value(i)));
        }
    } else {
        for (int i = 0; i <= 24; ++i) {
            pts.push_back(map(c.Value(t0 + (t1 - t0) * i / 24)));
        }
    }
    Curve2 out = simplified(std::move(pts), tol);
    return out.length() > 1e-7 ? std::optional(std::move(out)) : std::nullopt;
}

// --- Sections ---------------------------------------------------------------------------------------

// The bodies with everything on the plane's normal side taken away.
void cutBodies(const std::vector<kernel::NamedShape>& bodies, const gp_Pln& plane, Projection& out) {
    const gp_Dir n = plane.Axis().Direction();
    for (int i = 0; i < static_cast<int>(bodies.size()); ++i) {
        Bnd_Box box;
        if (!bodies[i].isNull()) {
            BRepBndLib::AddOptimal(bodies[i].shape, box, false, false);
        }
        if (box.IsVoid()) {
            continue;
        }
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        double nearest = std::numeric_limits<double>::max(), farthest = -nearest;
        for (int corner = 0; corner < 8; ++corner) {
            const gp_Pnt p(corner & 1 ? x1 : x0, corner & 2 ? y1 : y0, corner & 4 ? z1 : z0);
            const double h = gp_Vec(plane.Location(), p).Dot(gp_Vec(n));
            nearest = std::min(nearest, h);
            farthest = std::max(farthest, h);
        }
        if (farthest <= 1e-6) { // all of it behind the cut
            out.bodies.push_back(bodies[i]);
            out.source.push_back(i);
            continue;
        }
        if (nearest >= -1e-6) {
            continue; // all of it in front
        }
        // A box standing on the plane, larger than the body all round.
        const double size = 2.0 * gp_Pnt(x0, y0, z0).Distance(gp_Pnt(x1, y1, z1)) + 10.0;
        const gp_Pnt middle(0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1));
        const gp_Pnt foot = middle.Translated(gp_Vec(n) * -gp_Vec(plane.Location(), middle).Dot(gp_Vec(n)));
        const gp_Dir x = plane.XAxis().Direction(), y = n.Crossed(x);
        const gp_Pnt corner = foot.Translated((gp_Vec(x) + gp_Vec(y)) * (-0.5 * size));
        kernel::NamedShape tool;
        tool.shape = BRepPrimAPI_MakeBox(gp_Ax2(corner, n, x), size, size, size).Shape();
        for (TopExp_Explorer ex(tool.shape, TopAbs_FACE); ex.More(); ex.Next()) {
            tool.add(TopoDS::Face(ex.Current()), std::string(kSectionKey) + "/Cut");
        }
        // A boolean may touch up the shape it works on, which other threads may be reading: cut a copy.
        BRepBuilderAPI_Copy copy(bodies[i].shape, false, false);
        kernel::NamedShape own;
        own.shape = copy.Shape();
        for (const auto& [face, name] : bodies[i].faces) {
            own.add(TopoDS::Face(copy.ModifiedShape(face)), name);
        }
        std::string error;
        kernel::NamedShape cut = kernel::cut(own, tool, &error);
        if (cut.isNull()) {
            out.error = error.empty() ? "a body could not be cut" : error;
            out.bodies.push_back(bodies[i]);
            out.source.push_back(i);
        } else if (kernel::hasSolid(cut.shape)) {
            out.bodies.push_back(std::move(cut));
            out.source.push_back(i);
        }
    }
}

void findCutFaces(const gp_Pln& plane, const ViewAxes& axes, double deflection, Projection& out) {
    for (int b = 0; b < static_cast<int>(out.bodies.size()); ++b) {
        for (TopExp_Explorer ex(out.bodies[b].shape, TopAbs_FACE); ex.More(); ex.Next()) {
            const TopoDS_Face face = TopoDS::Face(ex.Current());
            const std::optional<gp_Pln> p = kernel::planeOfFace(face);
            if (!p || p->Axis().Direction().Dot(plane.Axis().Direction()) < 1.0 - 1e-9 ||
                plane.Distance(p->Location()) > 1e-5) {
                continue;
            }
            CutFace cut{b, {}};
            for (TopExp_Explorer w(face, TopAbs_WIRE); w.More(); w.Next()) {
                std::vector<P2> loop;
                for (BRepTools_WireExplorer e(TopoDS::Wire(w.Current()), face); e.More(); e.Next()) {
                    if (BRep_Tool::Degenerated(e.Current())) {
                        continue;
                    }
                    BRepAdaptor_Curve c(e.Current());
                    std::vector<P2> pts;
                    GCPnts_QuasiUniformDeflection points(c, deflection);
                    for (int i = 1; points.IsDone() && i <= points.NbPoints(); ++i) {
                        pts.push_back(axes.project(points.Value(i)));
                    }
                    if (e.Current().Orientation() == TopAbs_REVERSED) {
                        std::reverse(pts.begin(), pts.end());
                    }
                    if (!pts.empty()) {
                        loop.insert(loop.end(), pts.begin(), pts.end() - 1); // the next edge starts at its end
                    }
                }
                if (loop.size() >= 3) {
                    cut.loops.push_back(std::move(loop));
                }
            }
            if (!cut.loops.empty()) {
                out.cuts.push_back(std::move(cut));
            }
        }
    }
}

// --- Hidden-line removal -------------------------------------------------------------------------------

struct FoundEdges {
    LineKind kind;
    TopoDS_Shape edges;
    bool outlineOnly = false; // smooth edges and seams: drawn only where they are an outline
};
using Found = std::vector<FoundEdges>;

template <typename Lines>
Found collect(Lines& lines, bool hidden) {
    Found out;
    const auto take = [&out](LineKind kind, const TopoDS_Shape& edges, bool outlineOnly = false) {
        if (!edges.IsNull()) {
            out.push_back({kind, edges, outlineOnly});
        }
    };
    // By importance: where lines lie on top of each other, the first is drawn.
    take(LineKind::Visible, lines.VCompound());
    take(LineKind::Silhouette, lines.OutLineVCompound());
    take(LineKind::Silhouette, lines.Rg1LineVCompound(), true);
    take(LineKind::Silhouette, lines.RgNLineVCompound(), true);
    take(LineKind::Tangent, lines.Rg1LineVCompound());
    if (hidden) {
        take(LineKind::Hidden, lines.HCompound());
        take(LineKind::HiddenSilhouette, lines.OutLineHCompound());
        take(LineKind::HiddenSilhouette, lines.Rg1LineHCompound(), true);
        take(LineKind::HiddenSilhouette, lines.RgNLineHCompound(), true);
    }
    return out;
}

int freeformFaces(const ShapeMap& faces) {
    int count = 0;
    for (const TopoDS_Shape& face : faces) {
        const GeomAbs_SurfaceType type = BRepAdaptor_Surface(TopoDS::Face(face), false).GetType();
        count += type > GeomAbs_Torus ? 1 : 0;
    }
    return count;
}

Found hiddenLines(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, bool exact, double meshDeflection,
                  bool hidden) {
    const HLRAlgo_Projector projector(gp_Ax2(gp::Origin(), axes.normal, axes.right));
    if (exact) {
        Handle(HLRBRep_Algo) algo = new HLRBRep_Algo();
        // As one shape: between shapes, each face is tested against itself again for every other shape, which takes
        // seconds for ones whose own edges nearly cover each other.
        TopoDS_Compound all;
        BRep_Builder().MakeCompound(all);
        for (const kernel::NamedShape& b : bodies) {
            BRep_Builder().Add(all, b.shape);
        }
        algo->Add(all);
        algo->Projector(projector);
        {
            // The kernel looks for the outlines of faces with their limits in variables that every thread
            // shares: one view at a time, or lines go missing.
            static std::mutex outlines;
            const std::lock_guard one(outlines);
            std::string fault;
            if (!kernel::catchingFaults([&algo] { algo->Update(); }, &fault)) {
                throw Standard_Failure(fault.c_str());
            }
        }
        algo->Hide();
        HLRBRep_HLRToShape lines(algo);
        return collect(lines, hidden);
    }
    Handle(HLRBRep_PolyAlgo) algo = new HLRBRep_PolyAlgo();
    for (const kernel::NamedShape& b : bodies) {
        // Meshed on a copy: other threads may be reading this shape.
        BRepBuilderAPI_Copy copy(b.shape, false, true);
        kernel::triangulate(copy.Shape(), meshDeflection, 0.2);
        algo->Load(copy.Shape());
    }
    algo->Projector(projector);
    algo->Update();
    HLRBRep_PolyHLRToShape lines;
    lines.Update(algo);
    return collect(lines, hidden);
}

} // namespace

const char* orientationName(Orientation o) {
    switch (o) {
    case Orientation::Front: return "Front";
    case Orientation::Back: return "Back";
    case Orientation::Left: return "Left";
    case Orientation::Right: return "Right";
    case Orientation::Top: return "Top";
    case Orientation::Bottom: return "Bottom";
    case Orientation::Isometric: return "Isometric";
    }
    return "";
}

P2 ViewAxes::project(const gp_Pnt& p) const { return {p.XYZ().Dot(right.XYZ()), p.XYZ().Dot(up().XYZ())}; }

P2 ViewAxes::project(const gp_Dir& d) const { return {d.Dot(right), d.Dot(up())}; }

double ViewAxes::depth(const gp_Pnt& p) const { return p.XYZ().Dot(normal.XYZ()); }

gp_Pnt ViewAxes::lift(P2 p, double depth) const {
    return gp_Pnt(right.XYZ() * p.x + up().XYZ() * p.y + normal.XYZ() * depth);
}

bool ViewAxes::sameAs(const ViewAxes& o) const {
    return normal.Dot(o.normal) > 1.0 - 1e-9 && right.Dot(o.right) > 1.0 - 1e-9;
}

ViewAxes axesOf(Orientation o) {
    switch (o) {
    case Orientation::Front: return {gp_Dir(0, 0, 1), gp_Dir(1, 0, 0)};
    case Orientation::Back: return {gp_Dir(0, 0, -1), gp_Dir(-1, 0, 0)};
    case Orientation::Left: return {gp_Dir(-1, 0, 0), gp_Dir(0, 0, 1)};
    case Orientation::Right: return {gp_Dir(1, 0, 0), gp_Dir(0, 0, -1)};
    case Orientation::Top: return {gp_Dir(0, 1, 0), gp_Dir(1, 0, 0)};
    case Orientation::Bottom: return {gp_Dir(0, -1, 0), gp_Dir(1, 0, 0)};
    case Orientation::Isometric: return {gp_Dir(1, 1, 1), gp_Dir(1, 0, -1)};
    }
    return {};
}

std::optional<Curve2> projectEdge(const TopoDS_Edge& edge, const ViewAxes& axes, double deflection) {
    try {
        return curveOf(edge, deflection, 2.0 * deflection, axes.normal, [&axes](const gp_Pnt& p) { return axes.project(p); });
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
}

Projection project(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, const ProjectionOptions& options) {
    Projection out;
    try {
        if (options.section) {
            cutBodies(bodies, *options.section, out);
        } else {
            for (int i = 0; i < static_cast<int>(bodies.size()); ++i) {
                if (!bodies[i].isNull()) {
                    out.bodies.push_back(bodies[i]);
                    out.source.push_back(i);
                }
            }
        }
        Bnd_Box bounds;
        ShapeMap faces;
        for (const kernel::NamedShape& b : out.bodies) {
            BRepBndLib::Add(b.shape, bounds);
            TopExp::MapShapes(b.shape, TopAbs_FACE, faces);
        }
        if (bounds.IsVoid()) {
            return out;
        }
        const double size = std::sqrt(bounds.SquareExtent());
        out.exact = options.engine == ProjectionOptions::Engine::Exact ||
                    (options.engine == ProjectionOptions::Engine::Auto && faces.Extent() <= kExactFaces &&
                     freeformFaces(faces) <= kExactFreeform);
        const double meshDeflection = std::max(5e-4 * size, 1e-3);
        const double deflection = 0.25 * std::max(1e-4 * size, 1e-4);

        Found found;
        if (out.exact) {
            // Lettering seen edge-on and the like can be too much for it: then the mesh has to do.
            std::string why;
            bool drawn = false;
            try {
                drawn = kernel::catchingFaults(
                    [&] { found = hiddenLines(out.bodies, axes, true, meshDeflection, options.hidden); }, &why);
            } catch (const Standard_Failure& e) {
                why = e.what() ? e.what() : "";
            }
            if (!drawn || found.empty()) {
                spdlog::warn("drawing: drawn from the mesh, as the exact lines failed: {}", why);
                out.exact = false;
            }
        }
        if (!out.exact) {
            found = hiddenLines(out.bodies, axes, false, meshDeflection, options.hidden);
        }
        // How far apart two curves may be and still count as the same.
        const double tol = out.exact ? std::max(1e-4 * size, 1e-4) : 2.0 * meshDeflection;
        std::vector<ViewLine> raw, maybe; // `maybe`: outlines, if they turn out to be
        const auto flat = [](const gp_Pnt& p) { return P2{p.X(), p.Y()}; };
        for (FoundEdges& f : found) {
            BRepLib::BuildCurves3d(f.edges);
            for (TopExp_Explorer ex(f.edges, TopAbs_EDGE); ex.More(); ex.Next()) {
                if (std::optional<Curve2> c =
                        curveOf(TopoDS::Edge(ex.Current()), deflection, 4.0 * deflection, gp::DZ(), flat)) {
                    if (out.exact ? c->length() > 0.5 * tol : c->length() > 1e-6) {
                        out.box.add(c->box());
                        (f.outlineOnly ? maybe : raw).push_back({f.kind, std::move(*c), -1, {}, {}});
                    }
                }
            }
        }
        if (!out.exact) {
            joinChains(raw, 1e-5 * size); // the mesh engine draws a line per triangle
            joinChains(maybe, 1e-5 * size);
        }

        SourceFinder finder(out.bodies, axes, tol, out.box);
        // Smooth edges and seams that came as corners: an outline, a smooth edge or nothing.
        for (ViewLine& line : raw) {
            if (line.kind != LineKind::Visible && line.kind != LineKind::Hidden && line.kind != LineKind::Tangent) {
                continue;
            }
            const SourceFinder::Sort sort = finder.sortOf(line);
            if (sort == SourceFinder::Sort::Corner || (sort == SourceFinder::Sort::Smooth && line.kind == LineKind::Tangent)) {
                continue;
            }
            if (line.kind != LineKind::Tangent) {
                maybe.push_back({line.hidden() ? LineKind::HiddenSilhouette : LineKind::Silhouette, line.curve, -1, {}, {}});
            }
            const bool tangent = sort == SourceFinder::Sort::Smooth && line.kind == LineKind::Visible;
            line.kind = LineKind::Tangent;
            if (!tangent) {
                line.curve = Curve2{}; // nothing
            }
        }
        std::erase_if(raw, [](const ViewLine& l) { return l.curve.length() <= 0.0; });
        for (ViewLine& line : maybe) {
            if (finder.onOutline(line)) {
                raw.push_back(std::move(line));
            }
        }
        std::stable_sort(raw.begin(), raw.end(), [](const ViewLine& a, const ViewLine& b) { return a.kind < b.kind; });
        Overlaps overlaps(tol, out.box);
        for (ViewLine& line : raw) {
            if (line.kind == LineKind::Tangent && !options.tangent) {
                continue;
            }
            for (Curve2& rest : overlaps.uncovered(line.curve)) {
                for (ViewLine& piece : finder.findAll({line.kind, std::move(rest), -1, {}, {}})) {
                    if (!out.exact) {
                        sharpen(piece, axes);
                    }
                    overlaps.accept(piece.curve);
                    out.lines.push_back(std::move(piece));
                }
            }
        }
        joinPieces(out.lines, tol);
        if (options.section) {
            findCutFaces(*options.section, axes, deflection, out);
        }
    } catch (const Standard_Failure& e) {
        out.error = e.what() && *e.what() ? e.what() : "the view could not be projected";
    }
    return out;
}

Projection flatProjection(const kernel::NamedShape& blank, const ViewAxes& axes) {
    Projection result;
    result.bodies = {blank};
    result.source = {0};
    // Internal seams occur twice on the outward skin. Only the other
    // edges belong to the outline or the rim of a cut-out.
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> rim;
    for (TopExp_Explorer it(blank.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (!plane || !plane->Axis().Direction().IsEqual(axes.normal, 1e-6)) {
            continue;
        }
        for (TopExp_Explorer e(it.Current(), TopAbs_EDGE); e.More(); e.Next()) {
            if (!rim.RemoveKey(e.Current())) {
                rim.Add(e.Current());
            }
        }
    }
    for (const auto& shape : rim) {
        const auto edge = TopoDS::Edge(shape);
        if (auto curve = projectEdge(edge, axes, 0.005)) {
            result.box.add(curve->box());
            result.lines.push_back({LineKind::Visible, *curve, 0, edge, {}});
        }
    }
    return result;
}

} // namespace bl::drawing
