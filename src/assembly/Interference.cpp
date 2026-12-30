#include "assembly/Interference.h"

#include "assembly/StandardParts.h"
#include "assembly/SubAssembly.h"
#include "doc/Route.h"
#include "kernel/Inside.h"
#include "kernel/Measure.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_TShape.hxx>
#include <gp_Lin.hxx>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

namespace bl::assembly {
namespace {

// A plug or clip is intentional contact only for the wire that uses it.
// Identify the occurrence right down to the leaf, even for repeated assemblies.
using Contacts = std::map<QUuid, QStringList>;

Contacts contacts(const Component& c, const QString& parent = {}) {
    Contacts out;
    if (!c.part || c.suppressed) return out;
    if (c.assembly) {
        const auto prefix = parent + c.id.toString(QUuid::WithoutBraces) + QLatin1Char('/');
        for (const auto& child : c.assembly->components) {
            for (const auto& [id, guides] : contacts(child, prefix))
                out.emplace(QUuid::createUuidV5(child.id, id.toString()), guides);
        }
        return out;
    }
    for (const auto& f : c.part->features) {
        if (!f.routed) continue;
        QStringList guides;
        for (const auto& ref : c.part->external) {
            if (ref.feature != f.id || ref.kind != doc::ExternalReference::Kind::Route ||
                ref.owner != c.id || ref.failed) continue;
            auto key = parent + ref.source.toString(QUuid::WithoutBraces);
            for (const auto& step : ref.inside) key += QLatin1Char('/') + step.component.toString(QUuid::WithoutBraces);
            guides.push_back(key);
        }
        for (auto it = f.routed->finishes.begin(); it != f.routed->finishes.end(); ++it)
            out.emplace(it.key(), guides);
    }
    return out;
}

// A solid where its component puts it.
struct Placed {
    size_t component;
    TopoDS_Shape shape;
    Bnd_Box box;
    const TopoDS_TShape* solid; // the same for every copy of a part's solid
    gp_Trsf at;                 // where this copy of it is
    const BodyOwner* inside = nullptr; // the part it is in a sub-assembly
    QString occurrence;
    std::optional<QStringList> guides;
};

// A thread where its component puts it: from the axis's location `length` along it.
struct Thread {
    gp_Ax1 axis;
    double radius = 0.0; // of its nominal (major) diameter
    double length = 0.0;
    bool external = false; // on a shaft, not in a hole
};

// The volume two solids share; nullopt when the kernel cannot tell.
std::optional<Interference> common(const Placed& a, const Placed& b) {
    try {
        NCollection_List<TopoDS_Shape> arguments, tools;
        arguments.Append(a.shape);
        tools.Append(b.shape);
        BRepAlgoAPI_Common op;
        op.SetArguments(arguments);
        op.SetTools(tools);
        op.SetRunParallel(true);
        op.SetNonDestructive(true); // the parts are shared with the display, other components and threads
        op.Build();
        if (!op.IsDone() || op.HasErrors()) {
            return std::nullopt;
        }
        Interference out;
        out.shape = op.Shape();
        if (!out.shape.IsNull()) {
            out.volume = std::abs(kernel::shapeVolume(out.shape)); // as a part's own volume is worked out
        }
        return out;
    } catch (const Standard_Failure& f) {
        spdlog::warn("interference check failed: {}", f.what());
        return std::nullopt;
    }
}

// Faces that touch or fit exactly can leave slivers as thin as the kernel's tolerance: only a volume
// with some thickness (twice its volume over its surface) is an overlap.
bool solidOverlap(const Interference& i) {
    if (i.shape.IsNull() || i.volume <= 1e-9) {
        return false;
    }
    GProp_GProps surface;
    BRepGProp::SurfaceProperties(i.shape, surface);
    constexpr double kThin = 1e-4; // mm
    return 2.0 * i.volume > kThin * surface.Mass();
}

std::vector<Thread> threadsOf(const Component& c) {
    std::vector<Thread> out;
    const gp_Trsf at = c.placement.trsf();
    for (const doc::BuiltThread& t : knownThreads(*c.part)) {
        const double length = t.throughAll && std::isfinite(t.depth) ? std::max(t.length, t.depth) : t.length;
        if (t.diameter > 0.0 && length > 0.0) {
            out.push_back({t.axis.Transformed(at), 0.5 * t.diameter, length, t.external});
        }
    }
    return out;
}

// Points on the boundary of `solid`: along its edges and inside its faces.
std::vector<gp_Pnt> samplesOf(const TopoDS_Shape& solid) {
    std::vector<gp_Pnt> out;
    for (TopExp_Explorer e(solid, TopAbs_EDGE); e.More(); e.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(e.Current());
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        for (int k = 0; k <= 8; ++k) {
            out.push_back(curve.Value(curve.FirstParameter() + (curve.LastParameter() - curve.FirstParameter()) * k / 8.0));
        }
    }
    for (TopExp_Explorer f(solid, TopAbs_FACE); f.More(); f.Next()) {
        const TopoDS_Face& face = TopoDS::Face(f.Current());
        double u0, u1, v0, v1;
        BRepTools::UVBounds(face, u0, u1, v0, v1);
        const BRepAdaptor_Surface surface(face, false);
        for (int i = 1; i < 5; ++i) {
            for (int j = 1; j < 5; ++j) {
                const gp_Pnt2d uv(u0 + (u1 - u0) * i / 5.0, v0 + (v1 - v0) * j / 5.0);
                if (BRepClass_FaceClassifier(face, uv, 1e-7).State() == TopAbs_IN) {
                    out.push_back(surface.Value(uv.X(), uv.Y()));
                }
            }
        }
    }
    return out;
}

// Whether all of `points` lie in the thread `t`: between the bore (at least half the nominal diameter
// from the axis) and the nominal diameter, along the thread's length and its run-out (some four
// pitches of a coarse thread) past it.
bool inThread(const std::vector<gp_Pnt>& points, const Thread& t) {
    const double tol = 0.02 + 0.01 * t.radius;
    const double runOut = 1.3 * t.radius;
    const gp_XYZ o = t.axis.Location().XYZ(), d = t.axis.Direction().XYZ();
    return std::all_of(points.begin(), points.end(), [&](const gp_Pnt& p) {
        const gp_XYZ v = p.XYZ() - o;
        const double along = v.Dot(d), off = (v - d * along).Modulus();
        return along > -tol - (t.external ? runOut : 0.0) && along < t.length + runOut + tol && off < t.radius + tol &&
               off > 0.5 * t.radius;
    });
}

// Whether `screw` goes in `hole`: the same size on the same axis.
bool sameThread(const Thread& hole, const Thread& screw) {
    return !hole.external && screw.external && std::abs(hole.radius - screw.radius) < 0.03 * hole.radius &&
           hole.axis.Direction().IsParallel(screw.axis.Direction(), 1e-3) &&
           gp_Lin(hole.axis).Distance(screw.axis.Location()) < 0.02 + 0.01 * hole.radius;
}

// Whether all of `shared` lies where threads of `a` and `b` meet: a screw in a tapped hole or a nut.
bool threadedFit(const TopoDS_Shape& shared, const std::vector<Thread>& a, const std::vector<Thread>& b) {
    std::vector<std::pair<const Thread*, const Thread*>> fits; // hole, screw
    for (const auto* holes : {&a, &b}) {
        for (const auto* screws : {&a, &b}) {
            for (const Thread& hole : *holes) {
                for (const Thread& screw : *screws) {
                    if (sameThread(hole, screw)) {
                        fits.emplace_back(&hole, &screw);
                    }
                }
            }
        }
    }
    if (fits.empty()) {
        return false;
    }
    for (TopExp_Explorer it(shared, TopAbs_SOLID); it.More(); it.Next()) {
        const std::vector<gp_Pnt> points = samplesOf(it.Current());
        if (points.empty() || std::none_of(fits.begin(), fits.end(), [&points](const auto& fit) {
                return inThread(points, *fit.first) && inThread(points, *fit.second);
            })) {
            return false;
        }
    }
    return true;
}

// Whether a point a little inside one solid's surface is inside the other too: what a boolean that
// finds nothing in common has missed.
bool reaches(const Placed& a, const Placed& b) {
    constexpr double kDeep = 2e-3; // mm
    const auto freeform = [](const TopoDS_Shape& s) {
        for (TopExp_Explorer f(s, TopAbs_FACE); f.More(); f.Next()) {
            if (BRepAdaptor_Surface(TopoDS::Face(f.Current()), false).GetType() > GeomAbs_Torus) {
                return true;
            }
        }
        return false;
    };
    if (!freeform(a.shape) && !freeform(b.shape)) {
        return false; // it gets those right
    }
    for (const auto& [one, other] : {std::pair(&a, &b), std::pair(&b, &a)}) {
        kernel::Inside inside(other->shape), own(one->shape);
        int left = 300;
        for (TopExp_Explorer f(one->shape, TopAbs_FACE); f.More() && left > 0; f.Next()) {
            const TopoDS_Face& face = TopoDS::Face(f.Current());
            Bnd_Box box;
            BRepBndLib::Add(face, box, false);
            if (box.IsOut(other->box)) {
                continue;
            }
            double u0, u1, v0, v1;
            BRepTools::UVBounds(face, u0, u1, v0, v1);
            const BRepAdaptor_Surface surface(face, false);
            for (int i = 1; i <= 7; ++i) {
                for (int j = 1; j <= 3; ++j) {
                    gp_Pnt p;
                    gp_Vec du, dv;
                    surface.D1(u0 + (u1 - u0) * i / 8.0, v0 + (v1 - v0) * j / 4.0, p, du, dv);
                    gp_Vec in = dv.Crossed(du);
                    if (in.Magnitude() < 1e-12 || other->box.IsOut(p)) {
                        continue;
                    }
                    in *= (face.Orientation() == TopAbs_REVERSED ? -kDeep : kDeep) / in.Magnitude();
                    p.Translate(in);
                    --left;
                    if (inside.at(p, 1e-6) == TopAbs_IN && own.at(p, 1e-6) == TopAbs_IN) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

// As common(), but where that finds nothing though the solids do overlap (faces that lie on each
// other, such as a thread's in its nut), asked again with one of them a few micrometres aside.
std::optional<Interference> shared(const Placed& a, const Placed& b) {
    std::optional<Interference> found = common(a, b);
    if (found && solidOverlap(*found)) {
        return found;
    }
    try {
        if (!reaches(a, b)) {
            return found;
        }
        // Side by side, for each can take seconds on a thread; the first that finds something counts.
        const gp_Dir ways[] = {gp_Dir(0.61, 0.52, 0.60), gp_Dir(-0.47, 0.66, -0.58), gp_Dir(0.36, -0.71, 0.60), gp_Dir(-0.68, -0.41, 0.61)};
        std::vector<std::future<std::optional<Interference>>> tries;
        double by = 5e-4;
        for (const gp_Dir& way : ways) {
            gp_Trsf aside;
            aside.SetTranslation(gp_Vec(way) * by);
            Placed moved = b;
            moved.shape = b.shape.Moved(TopLoc_Location(aside));
            tries.push_back(std::async(std::launch::async, [&a, moved] { return common(a, moved); }));
            by *= 2.0;
        }
        for (auto& one : tries) {
            if (auto again = one.get(); again && solidOverlap(*again)) {
                return again; // once the others are done
            }
        }
    } catch (const Standard_Failure&) {
    }
    return std::nullopt; // they overlap, but not by how much
}

// Pairs that sit the same way: the same two solids with the same placement of one against the other.
using PairKey = std::array<long long, 14>;

PairKey keyOf(const Placed& a, const Placed& b, bool exact) {
    PairKey key{};
    key[0] = static_cast<long long>(reinterpret_cast<std::uintptr_t>(a.solid));
    key[1] = static_cast<long long>(reinterpret_cast<std::uintptr_t>(b.solid));
    const gp_Trsf relative = a.at.Inverted() * b.at;
    int k = 2;
    for (int row = 1; row <= 3; ++row) {
        for (int column = 1; column <= 4; ++column) {
            const double scale = column == 4 ? 1e5 : 1e8; // 10 nm along, 1e-8 turning
            // Rounding can put two nearly equal gaps on the same side of a strict limit.
            const double value = relative.Value(row, column);
            key[static_cast<size_t>(k++)] = exact ? std::bit_cast<long long>(value) : std::llround(value * scale);
        }
    }
    return key;
}

struct Compared {
    std::optional<Interference> shared; // nullopt: the kernel could not tell
    bool overlap = false;
    bool threaded = false;
};

} // namespace

double thinnest(const doc::PartModel& part) {
    double least = std::numeric_limits<double>::infinity();
    for (const doc::Body& body : part.bodies) {
        if (!body.visible || body.shape.IsNull()) {
            continue;
        }
        for (TopExp_Explorer solid(body.shape, TopAbs_SOLID); solid.More(); solid.Next()) {
            Bnd_Box box;
            BRepBndLib::AddOptimal(solid.Current(), box, false, false);
            if (box.IsVoid()) {
                continue;
            }
            const gp_XYZ size = box.CornerMax().XYZ() - box.CornerMin().XYZ();
            least = std::min({least, size.X(), size.Y(), size.Z()});
            std::vector<TopoDS_Face> faces;
            for (TopExp_Explorer f(solid.Current(), TopAbs_FACE); f.More(); f.Next()) {
                faces.push_back(TopoDS::Face(f.Current()));
            }
            // From points on each face straight in, to the wall's other side.
            const int across = faces.size() <= 60 ? 3 : faces.size() <= 300 ? 2 : 1;
            const size_t every = std::max<size_t>(1, faces.size() / 1500);
            IntCurvesFace_ShapeIntersector rays;
            rays.Load(solid.Current(), 1e-7);
            for (size_t k = 0; k < faces.size(); k += every) {
                const BRepAdaptor_Surface surface(faces[k], false);
                double u0, u1, v0, v1;
                BRepTools::UVBounds(faces[k], u0, u1, v0, v1);
                for (int i = 1; i <= across; ++i) {
                    for (int j = 1; j <= across; ++j) {
                        const gp_Pnt2d uv(u0 + (u1 - u0) * i / (across + 1), v0 + (v1 - v0) * j / (across + 1));
                        gp_Pnt p;
                        gp_Vec du, dv;
                        surface.D1(uv.X(), uv.Y(), p, du, dv);
                        gp_Vec in = dv.Crossed(du);
                        if (in.Magnitude() < 1e-12 || BRepClass_FaceClassifier(faces[k], uv, 1e-7).State() != TopAbs_IN) {
                            continue;
                        }
                        in.Normalize();
                        if (faces[k].Orientation() == TopAbs_REVERSED) {
                            in.Reverse();
                        }
                        rays.PerformNearest(gp_Lin(p, gp_Dir(in)), 1e-5, least);
                        if (!rays.IsDone() || rays.NbPnt() == 0) {
                            continue;
                        }
                        const BRepAdaptor_Surface other(rays.Face(1), false);
                        gp_Pnt q;
                        other.D1(rays.UParameter(1), rays.VParameter(1), q, du, dv);
                        const gp_Vec n = du.Crossed(dv);
                        // Its other side, not a slope of the same corner.
                        if (n.Magnitude() > 1e-12 && std::abs(n.Normalized().Dot(in)) > 0.7) {
                            least = std::min(least, rays.WParameter(1));
                        }
                    }
                }
            }
        }
    }
    return least;
}

bool hasHarness(const AssemblyModel& model) {
    return std::ranges::any_of(model.components, [](const Component& c) {
        return !contacts(c).empty();
    });
}

InterferenceResult findInterferences(const AssemblyModel& model, const QList<QUuid>& components,
                                     const std::function<bool(int, int)>& progress, bool within,
                                     const InterferenceOptions& options) {
    if (!std::isfinite(options.clearance) || options.clearance < 0) {
        throw std::invalid_argument("Give a non-negative clearance.");
    }
    const bool across = options.againstRest && !components.isEmpty();
    InterferenceResult result;
    std::map<const AssemblyModel*, std::vector<BodyOwner>> owners; // of the bodies of each sub-assembly
    std::vector<Placed> solids;
    std::vector<bool> selected(model.components.size());
    std::map<size_t, std::vector<Thread>> threads; // by component
    for (size_t i = 0; i < model.components.size(); ++i) {
        const Component& c = model.components[i];
        selected[i] = components.contains(c.id);
        if (!c.part || c.suppressed || (components.isEmpty() || across ? c.hidden : !selected[i])) {
            continue;
        }
        const gp_Trsf placement = c.placement.trsf();
        const TopLoc_Location at(placement);
        const std::vector<BodyOwner>* inside = nullptr;
        if (within && c.assembly) {
            const auto [it, fresh] = owners.try_emplace(c.assembly.get());
            if (fresh) {
                it->second = bodyOwners(*c.assembly);
            }
            inside = it->second.size() == c.part->bodies.size() ? &it->second : nullptr;
        }
        const auto connections = contacts(c);
        const auto key = c.id.toString(QUuid::WithoutBraces);
        for (size_t b = 0; b < c.part->bodies.size(); ++b) {
            const doc::Body& body = c.part->bodies[b];
            if (!body.visible || body.shape.IsNull()) {
                continue;
            }
            for (TopExp_Explorer it(body.shape, TopAbs_SOLID); it.More(); it.Next()) {
                Placed p{i, it.Current().Moved(at), {}, it.Current().TShape().get(),
                         placement * it.Current().Location().Transformation(), inside ? &(*inside)[b] : nullptr};
                p.occurrence = p.inside ? key + QLatin1Char('/') + p.inside->id : key;
                if (auto g = connections.find(body.id); g != connections.end()) p.guides = g->second;
                BRepBndLib::AddOptimal(p.shape, p.box, false, false);
                solids.push_back(std::move(p));
            }
        }
        threads[i] = threadsOf(c);
    }
    std::vector<std::pair<size_t, size_t>> near;
    for (size_t i = 0; i < solids.size(); ++i) {
        for (size_t j = i + 1; j < solids.size(); ++j) {
            const Placed &a = solids[i], &b = solids[j];
            if (a.component == b.component && !(a.inside && b.inside && a.inside->id != b.inside->id)) continue;
            if (across && selected[a.component] == selected[b.component]) continue;
            if (options.harnessesOnly && !a.guides && !b.guides) continue;
            if (!a.box.IsOut(b.box) || (options.clearance > 0 && a.box.Distance(b.box) < options.clearance)) {
                if ((a.guides && a.guides->contains(b.occurrence)) || (b.guides && b.guides->contains(a.occurrence))) continue;
                near.emplace_back(i, j);
            }
        }
    }
    result.pairs = static_cast<int>(near.size());

    // Each way two solids can sit is compared once; its copies take the answer, moved where they are.
    std::map<PairKey, size_t> firstOf;
    std::vector<size_t> sameAs(near.size()); // the comparison that answers each pair
    std::vector<size_t> work;                // the pairs compared (indices into near)
    for (size_t k = 0; k < near.size(); ++k) {
        const auto key = keyOf(solids[near[k].first], solids[near[k].second], options.clearance > 0);
        const auto [it, fresh] = firstOf.try_emplace(key, work.size());
        if (fresh) {
            work.push_back(k);
        }
        sameAs[k] = it->second;
    }
    std::vector<Compared> answers(work.size());
    std::vector<char> answered(work.size(), 0);
    const std::map<size_t, std::vector<Thread>>& threadsOfComponent = threads;
    const auto compare = [&](size_t w) {
        const auto [i, j] = near[work[w]];
        Compared& c = answers[w];
        // Separated boxes rule out a boolean, even when they are in clearance range.
        c.shared = solids[i].box.IsOut(solids[j].box) ? Interference{} : shared(solids[i], solids[j]);
        if (c.shared && solidOverlap(*c.shared)) {
            c.overlap = true;
            try {
                c.threaded = threadedFit(c.shared->shape, threadsOfComponent.at(solids[i].component),
                                         threadsOfComponent.at(solids[j].component));
            } catch (const Standard_Failure&) {
                c.threaded = false;
            }
        } else if (c.shared && options.clearance > 0) {
            try {
                const auto gap = kernel::measurePair(solids[i].shape, solids[j].shape);
                if (!gap.valid) c.shared.reset();
                else if (gap.distance < options.clearance) c.shared->gap = Gap{gap.distance, gap.p1, gap.p2};
            } catch (const Standard_Failure&) {
                c.shared.reset();
            }
        }
    };

    // On several threads; this one tells `progress` how far they got.
    std::atomic<size_t> next{0}, finished{0};
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::condition_variable wake;
    const auto worker = [&] {
        for (size_t w; !stop && (w = next++) < work.size();) {
            compare(w);
            answered[w] = 1;
            ++finished;
            wake.notify_one();
        }
    };
    const size_t count = std::min<size_t>(work.size(), std::max(1u, std::thread::hardware_concurrency()));
    if (count <= 1) {
        for (size_t w = 0; w < work.size(); ++w) {
            if (progress && !progress(static_cast<int>(w), static_cast<int>(work.size()))) {
                result.cancelled = true;
                break;
            }
            compare(w);
            answered[w] = 1;
        }
    } else {
        std::vector<std::thread> pool;
        for (size_t t = 0; t < count; ++t) {
            pool.emplace_back(worker);
        }
        while (finished < work.size() && !stop) {
            std::unique_lock lock(mutex);
            wake.wait_for(lock, std::chrono::milliseconds(50));
            lock.unlock();
            if (progress && !progress(static_cast<int>(finished.load()), static_cast<int>(work.size()))) {
                stop = true;
                result.cancelled = true;
            }
        }
        for (std::thread& t : pool) {
            t.join();
        }
    }

    // Two parts with several solids: one entry. Parts of sub-assemblies: each by itself.
    using Pair = std::pair<std::pair<size_t, size_t>, std::pair<int, int>>;
    std::map<Pair, Interference> byPair, threadedByPair, gaps;
    for (size_t k = 0; k < near.size(); ++k) {
        const size_t w = sameAs[k];
        if (!answered[w]) {
            continue;
        }
        const Compared& c = answers[w];
        if (!c.shared) {
            ++result.failed;
            continue;
        }
        if (!c.overlap && !c.shared->gap) continue;
        const auto [i, j] = near[k];
        TopoDS_Shape shape = c.shared->shape;
        auto gap = c.shared->gap;
        if (work[w] != k) { // a copy: the answer moved from where the compared pair is to here
            const Placed& compared = solids[near[work[w]].first];
            const auto move = solids[i].at * compared.at.Inverted();
            if (gap) {
                gap->first.Transform(move);
                gap->second.Transform(move);
            } else {
                shape = shape.Moved(TopLoc_Location(move));
            }
        }
        const auto placeOf = [](const Placed& p) { return p.inside ? p.inside->order : -1; };
        const auto nameOf = [](const Placed& p) { return p.inside ? p.inside->name : QString(); };
        const bool turned = std::pair(solids[j].component, placeOf(solids[j])) < std::pair(solids[i].component, placeOf(solids[i]));
        const Placed &one = solids[turned ? j : i], &other = solids[turned ? i : j];
        const Pair key{{one.component, other.component}, {placeOf(one), placeOf(other)}};
        Interference& entry = (gap ? gaps : c.threaded ? threadedByPair : byPair)[key];
        entry.inside = {nameOf(one), nameOf(other)};
        entry.paths = {one.inside ? one.inside->id : QString(), other.inside ? other.inside->id : QString()};
        if (gap) {
            if (turned) std::swap(gap->first, gap->second);
            if (!entry.gap || entry.gap->distance > gap->distance) entry.gap = gap;
            continue;
        }
        if (entry.volume > 0.0) {
            BRep_Builder builder;
            TopoDS_Compound both;
            builder.MakeCompound(both);
            builder.Add(both, entry.shape);
            builder.Add(both, shape);
            entry.shape = both;
        } else {
            entry.shape = shape;
        }
        entry.volume += c.shared->volume;
    }
    for (auto& [pair, entry] : gaps) {
        if (!threadedByPair.contains(pair)) byPair.try_emplace(pair, std::move(entry));
    }
    const auto take = [&](std::map<Pair, Interference>& from, std::vector<Interference>& to) {
        for (auto& [pair, entry] : from) {
            entry.first = model.components[pair.first.first].id;
            entry.second = model.components[pair.first.second].id;
            if (const auto it = model.ignoredFits.find(entry.key());
                options.respectIgnored && it != model.ignoredFits.end() && (entry.gap || it->second.overlap)) {
                entry.reason = it->second.reason;
                result.ignored.push_back(std::move(entry));
            } else {
                to.push_back(std::move(entry));
            }
        }
        std::stable_sort(to.begin(), to.end(), [](const Interference& a, const Interference& b) {
            if (a.gap && b.gap) return a.gap->distance < b.gap->distance;
            return a.volume > b.volume;
        });
    };
    take(byPair, result.found);
    take(threadedByPair, result.threaded);
    spdlog::info("interference: {} pair(s), {} compared, {} interfere, {} threaded fit(s), {} failed", result.pairs,
                 work.size(), result.found.size(), result.threaded.size(), result.failed);
    return result;
}

} // namespace bl::assembly
