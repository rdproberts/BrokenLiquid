#include "drawing/Projection.h"

#include "core/ProcessInfo.h"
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
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <HLRAlgo_Projector.hxx>
#include <HLRBRep_Algo.hxx>
#include <HLRBRep_Data.hxx>
#include <HLRBRep_FaceData.hxx>
#include <HLRBRep_HLRToShape.hxx>
#include <HLRBRep_Hider.hxx>
#include <HLRBRep_PolyAlgo.hxx>
#include <HLRBRep_PolyHLRToShape.hxx>
#include <HLRBRep_ShapeBounds.hxx>
#include <NCollection_DataMap.hxx>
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
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <cstdio>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <tuple>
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
// What gets past both but still takes this long (processor time, so that a busy computer draws the same).
constexpr double kExactSeconds = 5.0;
constexpr double kMostSeconds = 60.0; // by the clock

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
void cutBodies(const std::vector<kernel::NamedShape>& bodies, const gp_Pln& plane, const std::vector<char>& whole, Projection& out) {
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
        if (static_cast<size_t>(i) < whole.size() && whole[static_cast<size_t>(i)]) {
            out.bodies.push_back(bodies[i]);
            out.source.push_back(i);
            continue;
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

// What HLRBRep_Algo::Hide() does for the one shape it has, face by face, so that it can be stopped: false when
// `stop` said so. The largest plain faces come first: what they cover needs no more looking at.
template <typename Stop>
bool hideLines(HLRBRep_Algo& algo, const Stop& stop) {
    const Handle(HLRBRep_Data) data = algo.DataStructure();
    if (data.IsNull() || data->NbFaces() == 0 || algo.NbShapes() != 1) {
        algo.Hide();
        return true;
    }
    algo.Select(1);
    algo.InitEdgeStatus();
    int v1 = 0, v2 = 0, e1 = 0, e2 = 0, f1 = 0, f2 = 0;
    algo.ShapeBounds(1).Bounds(v1, v2, e1, e2, f1, f2);
    if (e2 >= e1) {
        HLRBRep_Hider hider(data);
        NCollection_Array1<HLRBRep_FaceData>& faces = data->FDataArray();
        struct Place {
            int face;
            int rank;
            double size;
            bool freeform;
        };
        std::vector<Place> order;
        for (int f = 1; f <= data->NbFaces(); ++f) {
            HLRBRep_FaceData& face = faces.ChangeValue(f);
            if (face.Side()) {
                hider.OwnHiding(f);
            }
            const bool simple = face.Plane() || face.Cylinder() || face.Cone() || face.Sphere() || face.Torus();
            int rank = face.Plane() ? 10 : face.Cylinder() ? 9 : face.Cone() ? 8 : face.Sphere() ? 7 : face.Torus() ? 6 : 0;
            rank -= (face.Cut() ? 10 : 0) + (face.Side() ? 100 : 0) + (face.WithOutL() ? 20 : 0);
            order.push_back({f, rank, face.Size(), !simple});
        }
        std::ranges::stable_sort(order, [](const Place& a, const Place& b) { return std::tie(a.rank, a.size) > std::tie(b.rank, b.size); });
        NCollection_DataMap<TopoDS_Shape, BRepTopAdaptor_Tool, TopTools_ShapeMapHasher> tools;
        for (const Place& p : order) {
            if (!faces.ChangeValue(p.face).Hiding()) {
                continue;
            }
            // One freeform face can take half a minute over all the edges, so those come a few at a time. First its
            // own alone, which tells whether it covers itself: if so, every go looks at them again.
            int step = e2 - e1 + 1;
            if (p.freeform) {
                data->InitBoundSort(algo.ShapeBounds(1).MinMax(), e1, e1 - 1);
                hider.Hide(p.face, tools);
                step = faces.ChangeValue(p.face).Simple() ? 6 : std::max(12, (e2 - e1) / 16 + 1);
            }
            for (int from = e1; from <= e2; from += step) {
                if (stop()) {
                    return false;
                }
                data->InitBoundSort(algo.ShapeBounds(1).MinMax(), from, std::min(from + step - 1, e2));
                hider.Hide(p.face, tools);
            }
        }
    }
    algo.Select();
    return true;
}

// `stop`: of the exact lines, asked now and then. When it says so, none are found.
template <typename Stop>
Found hiddenLines(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, bool exact, double meshDeflection,
                  bool hidden, const Stop& stop) {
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
        if (stop() || !hideLines(*algo, stop)) {
            return {};
        }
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

// The exact lines of bodies with freeform faces, found on a thread of their own: over one edge and one such face
// the library can spend ten seconds, and nothing stops it there. After kExactSeconds (`late`), or when `stopAsked`
// says so (`stopped`), this returns at once with nothing, and the thread ends when it gets to ask.
template <typename StopAsked>
Found exactLinesApart(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, double meshDeflection, bool hidden,
                      const StopAsked& stopAsked, bool& late, bool& stopped, std::string& why) {
    struct Work {
        std::vector<kernel::NamedShape> bodies;
        std::mutex lock;
        std::condition_variable changed;
        std::atomic<bool> stop = false;
        bool done = false;
        Found found;
        std::string why;
    };
    const auto work = std::make_shared<Work>();
    for (const kernel::NamedShape& b : bodies) { // its own, as others may work on these while it runs on
        work->bodies.emplace_back().shape = BRepBuilderAPI_Copy(b.shape, false, false).Shape();
    }
    std::thread thread([work, axes, meshDeflection, hidden] {
        Found found;
        std::string fault;
        try {
            kernel::catchingFaults(
                [&] { found = hiddenLines(work->bodies, axes, true, meshDeflection, hidden, [&work] { return work->stop.load(); }); },
                &fault);
        } catch (const Standard_Failure& e) {
            fault = e.what() ? e.what() : "";
        } catch (const std::exception& e) {
            fault = e.what();
        }
        const std::lock_guard guard(work->lock);
        work->found = std::move(found);
        work->why = std::move(fault);
        work->done = true;
        work->changed.notify_all();
    });
    const auto started = std::chrono::steady_clock::now();
    std::unique_lock guard(work->lock);
    while (!work->changed.wait_for(guard, std::chrono::milliseconds(20), [&work] { return work->done; })) {
        const std::chrono::duration<double> passed = std::chrono::steady_clock::now() - started;
        late = process::threadSeconds(thread.native_handle()) > kExactSeconds || passed.count() > kMostSeconds;
        stopped = !late && stopAsked();
        if (late || stopped) {
            work->stop = true;
            thread.detach();
            return {};
        }
    }
    guard.unlock();
    thread.join();
    why = work->why;
    return std::move(work->found);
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

namespace {

// What is drawn of the bodies.
void bodiesOf(const std::vector<kernel::NamedShape>& bodies, const ProjectionOptions& options, Projection& out) {
    if (options.section) {
        cutBodies(bodies, *options.section, options.whole, out);
        return;
    }
    for (int i = 0; i < static_cast<int>(bodies.size()); ++i) {
        if (!bodies[i].isNull()) {
            out.bodies.push_back(bodies[i]);
            out.source.push_back(i);
        }
    }
}

// A number that differs when shapes do: made from where their edges and faces are, to a hundred-thousandth of a
// millimetre.
class Digest {
public:
    void add(double v) { add(static_cast<std::uint64_t>(std::llround(v * 1e5))); }
    void add(std::uint64_t v) {
        for (int i = 0; i < 8; ++i, v >>= 8) {
            m_hash = (m_hash ^ (v & 0xff)) * 1099511628211u; // FNV-1a
        }
    }
    void add(const gp_Pnt& p) { add(p.X()), add(p.Y()), add(p.Z()); }
    void add(const gp_Dir& d) { add(100.0 * d.X()), add(100.0 * d.Y()), add(100.0 * d.Z()); }
    void add(const TopoDS_Shape& shape) {
        ShapeMap parts;
        TopExp::MapShapes(shape, TopAbs_EDGE, parts);
        for (const TopoDS_Shape& s : parts) {
            const TopoDS_Edge& edge = TopoDS::Edge(s);
            if (BRep_Tool::Degenerated(edge)) {
                continue;
            }
            const BRepAdaptor_Curve curve(edge);
            const double a = curve.FirstParameter(), b = curve.LastParameter();
            add(static_cast<std::uint64_t>(curve.GetType()));
            for (const double t : {0.0, 0.37, 0.71, 1.0}) {
                add(curve.Value(a + (b - a) * t));
            }
        }
        add(static_cast<std::uint64_t>(parts.Extent()));
        parts.Clear();
        TopExp::MapShapes(shape, TopAbs_FACE, parts);
        for (const TopoDS_Shape& s : parts) {
            const BRepAdaptor_Surface surface(TopoDS::Face(s), false);
            double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
            BRepTools::UVBounds(TopoDS::Face(s), u0, u1, v0, v1);
            add(static_cast<std::uint64_t>(surface.GetType()) * 4 + static_cast<std::uint64_t>(s.Orientation()));
            add(surface.Value(u0 + 0.43 * (u1 - u0), v0 + 0.57 * (v1 - v0)));
        }
        add(static_cast<std::uint64_t>(parts.Extent()));
    }
    std::uint64_t value() const { return m_hash; }

private:
    std::uint64_t m_hash = 14695981039346656037u;
};

} // namespace

std::string projectionKey(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, const ProjectionOptions& options) {
    Digest digest;
    try {
        NCollection_DataMap<TopoDS_Shape, std::uint64_t, TopTools_ShapeMapHasher> known; // copies of a part, by its own shape
        for (const kernel::NamedShape& b : bodies) {
            if (b.isNull()) {
                digest.add(std::uint64_t(0));
                continue;
            }
            const TopoDS_Shape own = b.shape.Located(TopLoc_Location());
            const std::uint64_t* made = known.Seek(own);
            if (!made) {
                Digest one;
                one.add(own);
                known.Bind(own, one.value());
                made = known.Seek(own);
            }
            digest.add(*made);
            const gp_Trsf at = b.shape.Location().Transformation();
            for (int row = 1; row <= 3; ++row) {
                for (int column = 1; column <= 4; ++column) {
                    digest.add((column < 4 ? 1000.0 : 1.0) * at.Value(row, column));
                }
            }
        }
    } catch (const Standard_Failure&) {
        return {};
    }
    digest.add(axes.normal);
    digest.add(axes.right);
    digest.add(static_cast<std::uint64_t>(options.engine) * 4 + (options.hidden ? 2 : 0) + (options.tangent ? 1 : 0));
    if (options.section) {
        digest.add(options.section->Location());
        digest.add(options.section->Axis().Direction());
        for (size_t i = 0; i < options.whole.size(); ++i) {
            if (options.whole[i]) {
                digest.add(static_cast<std::uint64_t>(i));
            }
        }
    }
    char text[32];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(digest.value()));
    return text;
}

StoredProjection stored(const Projection& projection, std::string key) {
    StoredProjection out;
    out.key = std::move(key);
    std::vector<ShapeMap> edges(projection.bodies.size()), faces(projection.bodies.size());
    for (size_t i = 0; i < projection.bodies.size(); ++i) {
        TopExp::MapShapes(projection.bodies[i].shape, TopAbs_EDGE, edges[i]);
        TopExp::MapShapes(projection.bodies[i].shape, TopAbs_FACE, faces[i]);
        out.edges.push_back(edges[i].Extent());
    }
    for (const ViewLine& line : projection.lines) {
        const bool known = line.body >= 0 && line.body < static_cast<int>(edges.size());
        const auto body = static_cast<size_t>(known ? line.body : 0);
        out.from.push_back({known && !line.edge.IsNull() ? edges[body].FindIndex(line.edge) : 0,
                            known && !line.face.IsNull() ? faces[body].FindIndex(line.face) : 0});
    }
    return out;
}

std::optional<Projection> restored(const std::vector<kernel::NamedShape>& bodies, const ProjectionOptions& options,
                                   const Projection& kept, const StoredProjection& from) {
    if (from.from.size() != kept.lines.size()) {
        return std::nullopt;
    }
    Projection out = kept;
    out.bodies.clear();
    out.source.clear();
    try {
        bodiesOf(bodies, options, out);
        if (out.bodies.size() != from.edges.size()) {
            return std::nullopt;
        }
        std::vector<ShapeMap> edges(out.bodies.size()), faces(out.bodies.size());
        for (size_t i = 0; i < out.bodies.size(); ++i) {
            TopExp::MapShapes(out.bodies[i].shape, TopAbs_EDGE, edges[i]);
            TopExp::MapShapes(out.bodies[i].shape, TopAbs_FACE, faces[i]);
            if (edges[i].Extent() != from.edges[i]) {
                return std::nullopt;
            }
        }
        for (size_t i = 0; i < out.lines.size(); ++i) {
            ViewLine& line = out.lines[i];
            const auto [edge, face] = from.from[i];
            if (line.body >= static_cast<int>(edges.size()) || (line.body < 0 && (edge > 0 || face > 0))) {
                return std::nullopt;
            }
            const auto body = static_cast<size_t>(std::max(line.body, 0));
            if ((edge > 0 && edge > edges[body].Extent()) || (face > 0 && face > faces[body].Extent())) {
                return std::nullopt;
            }
            line.edge = edge > 0 ? TopoDS::Edge(edges[body](edge)) : TopoDS_Edge();
            line.face = face > 0 ? TopoDS::Face(faces[body](face)) : TopoDS_Face();
        }
    } catch (const Standard_Failure&) {
        return std::nullopt;
    }
    return out;
}

Projection project(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, const ProjectionOptions& options) {
    const auto started = std::chrono::steady_clock::now();
    Projection out;
    try {
        bodiesOf(bodies, options, out);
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
        const int freeform = freeformFaces(faces);
        out.exact = options.engine == ProjectionOptions::Engine::Exact ||
                    (options.engine == ProjectionOptions::Engine::Auto && faces.Extent() <= kExactFaces && freeform <= kExactFreeform);
        const double meshDeflection = std::max(5e-4 * size, 1e-3);
        const double deflection = 0.25 * std::max(1e-4 * size, 1e-4);

        Found found;
        if (out.exact) {
            // Lettering seen edge-on, springs and the like can be too much for it: then the mesh has to do.
            std::string why;
            bool late = false;
            const auto stopAsked = [&] {
                if (!(options.stopped && *options.stopped) &&
                    !kernel::stopAsked(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count())) {
                    return false;
                }
                if (options.stopped) {
                    *options.stopped = true; // the other views, too
                }
                return true;
            };
            if (freeform == 0 || options.engine == ProjectionOptions::Engine::Exact) {
                try {
                    kernel::catchingFaults(
                        [&] {
                            found = hiddenLines(out.bodies, axes, true, meshDeflection, options.hidden, [&] {
                                late = options.engine == ProjectionOptions::Engine::Auto &&
                                       std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() > kMostSeconds;
                                out.stopped = stopAsked();
                                return out.stopped || late;
                            });
                        },
                        &why);
                } catch (const Standard_Failure& e) {
                    why = e.what() ? e.what() : "";
                }
            } else {
                found = exactLinesApart(out.bodies, axes, meshDeflection, options.hidden, stopAsked, late, out.stopped, why);
            }
            if (late || out.stopped) {
                spdlog::info("drawing: drawn from the mesh, as the exact lines {}", late ? "take too long" : "were stopped");
                out.exact = false;
            } else if (found.empty()) {
                spdlog::warn("drawing: drawn from the mesh, as the exact lines failed: {}", why);
                out.exact = false;
            }
        }
        if (!out.exact) {
            found = hiddenLines(out.bodies, axes, false, meshDeflection, options.hidden, [] { return false; });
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
    for (ViewLine& line : out.lines) {
        if (line.curve.type == Curve2::Type::Polyline && line.curve.points.size() == 2) {
            line.curve = Curve2::line(line.curve.points.front(), line.curve.points.back());
        }
    }
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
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
