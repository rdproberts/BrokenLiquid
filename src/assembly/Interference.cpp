#include "assembly/Interference.h"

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
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_TShape.hxx>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace bl::assembly {
namespace {

// A solid where its component puts it.
struct Placed {
    size_t component;
    TopoDS_Shape shape;
    Bnd_Box box;
    const TopoDS_TShape* solid; // the same for every copy of a part's solid
    gp_Trsf at;                 // where this copy of it is
};

// The thread of a tapped hole where its component puts it: from the axis's location `length` along it.
struct Thread {
    gp_Ax1 axis;
    double radius = 0.0; // of its nominal (major) diameter
    double length = 0.0;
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
        op.SetNonDestructive(true); // the parts are shared with the display, other components and threads
        op.Build();
        if (!op.IsDone() || op.HasErrors()) {
            return std::nullopt;
        }
        Interference out;
        out.shape = op.Shape();
        if (!out.shape.IsNull()) {
            GProp_GProps volume;
            BRepGProp::VolumeProperties(out.shape, volume);
            out.volume = std::abs(volume.Mass());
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
    for (const doc::BuiltThread& t : c.part->threads) {
        const double length = t.throughAll && std::isfinite(t.depth) ? std::max(t.length, t.depth) : t.length;
        if (t.diameter > 0.0 && length > 0.0) {
            out.push_back({t.axis.Transformed(at), 0.5 * t.diameter, length});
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

// Whether all of `shared` lies in the thread of one of `threads`: between the bore (at least half
// the nominal diameter from the axis) and the nominal diameter, along the thread's length and its
// run-out (some four pitches of a coarse thread) below it.
bool inThread(const TopoDS_Shape& shared, const std::vector<Thread>& threads) {
    if (threads.empty()) {
        return false;
    }
    for (TopExp_Explorer it(shared, TopAbs_SOLID); it.More(); it.Next()) {
        const std::vector<gp_Pnt> points = samplesOf(it.Current());
        const bool fits = !points.empty() && std::any_of(threads.begin(), threads.end(), [&points](const Thread& t) {
            const double tol = 0.02 + 0.01 * t.radius;
            const double runOut = 1.3 * t.radius;
            const gp_XYZ o = t.axis.Location().XYZ(), d = t.axis.Direction().XYZ();
            return std::all_of(points.begin(), points.end(), [&](const gp_Pnt& p) {
                const gp_XYZ v = p.XYZ() - o;
                const double along = v.Dot(d), off = (v - d * along).Modulus();
                return along > -tol && along < t.length + runOut + tol && off < t.radius + tol && off > 0.5 * t.radius;
            });
        });
        if (!fits) {
            return false;
        }
    }
    return true;
}

// Pairs that sit the same way: the same two solids with the same placement of one against the other.
using PairKey = std::array<long long, 14>;

PairKey keyOf(const Placed& a, const Placed& b) {
    PairKey key{};
    key[0] = static_cast<long long>(reinterpret_cast<std::uintptr_t>(a.solid));
    key[1] = static_cast<long long>(reinterpret_cast<std::uintptr_t>(b.solid));
    const gp_Trsf relative = a.at.Inverted() * b.at;
    int k = 2;
    for (int row = 1; row <= 3; ++row) {
        for (int column = 1; column <= 4; ++column) {
            const double scale = column == 4 ? 1e5 : 1e8; // 10 nm along, 1e-8 turning
            key[static_cast<size_t>(k++)] = std::llround(relative.Value(row, column) * scale);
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

InterferenceResult findInterferences(const AssemblyModel& model, const QList<QUuid>& components,
                                     const std::function<bool(int, int)>& progress) {
    InterferenceResult result;
    std::vector<Placed> solids;
    std::map<size_t, std::vector<Thread>> threads; // by component
    for (size_t i = 0; i < model.components.size(); ++i) {
        const Component& c = model.components[i];
        if (!c.part || c.suppressed || (components.isEmpty() ? c.hidden : !components.contains(c.id))) {
            continue;
        }
        const gp_Trsf placement = c.placement.trsf();
        const TopLoc_Location at(placement);
        for (const doc::Body& body : c.part->bodies) {
            if (!body.visible || body.shape.IsNull()) {
                continue;
            }
            for (TopExp_Explorer it(body.shape, TopAbs_SOLID); it.More(); it.Next()) {
                Placed p{i, it.Current().Moved(at), {}, it.Current().TShape().get(),
                         placement * it.Current().Location().Transformation()};
                BRepBndLib::AddOptimal(p.shape, p.box, false, false);
                solids.push_back(std::move(p));
            }
        }
        threads[i] = threadsOf(c);
    }
    std::vector<std::pair<size_t, size_t>> near;
    for (size_t i = 0; i < solids.size(); ++i) {
        for (size_t j = i + 1; j < solids.size(); ++j) {
            if (solids[i].component != solids[j].component && !solids[i].box.IsOut(solids[j].box)) {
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
        const auto [it, fresh] = firstOf.try_emplace(keyOf(solids[near[k].first], solids[near[k].second]), work.size());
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
        c.shared = common(solids[i], solids[j]);
        if (c.shared && solidOverlap(*c.shared)) {
            c.overlap = true;
            try {
                c.threaded = inThread(c.shared->shape, threadsOfComponent.at(solids[i].component)) ||
                             inThread(c.shared->shape, threadsOfComponent.at(solids[j].component));
            } catch (const Standard_Failure&) {
                c.threaded = false;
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

    std::map<std::pair<size_t, size_t>, Interference> byPair, threadedByPair; // two components with several solids: one entry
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
        if (!c.overlap) {
            continue;
        }
        const auto [i, j] = near[k];
        TopoDS_Shape shape = c.shared->shape;
        if (work[w] != k) { // a copy: the answer moved from where the compared pair is to here
            const Placed& compared = solids[near[work[w]].first];
            shape = shape.Moved(TopLoc_Location(solids[i].at * compared.at.Inverted()));
        }
        Interference& entry = (c.threaded ? threadedByPair : byPair)[std::minmax(solids[i].component, solids[j].component)];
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
    const auto take = [&model](std::map<std::pair<size_t, size_t>, Interference>& from, std::vector<Interference>& to) {
        for (auto& [pair, entry] : from) {
            entry.first = model.components[pair.first].id;
            entry.second = model.components[pair.second].id;
            to.push_back(std::move(entry));
        }
        std::stable_sort(to.begin(), to.end(), [](const Interference& a, const Interference& b) { return a.volume > b.volume; });
    };
    take(byPair, result.found);
    take(threadedByPair, result.threaded);
    spdlog::info("interference: {} pair(s), {} compared, {} interfere, {} threaded fit(s), {} failed", result.pairs,
                 work.size(), result.found.size(), result.threaded.size(), result.failed);
    return result;
}

} // namespace bl::assembly
