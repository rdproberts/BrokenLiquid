#include "assembly/Interference.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace bl::assembly {
namespace {

// A solid where its component puts it.
struct Placed {
    size_t component;
    TopoDS_Shape shape;
    Bnd_Box box;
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
        op.SetNonDestructive(true); // the parts are shared with the display and other components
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

} // namespace

InterferenceResult findInterferences(const AssemblyModel& model, const QList<QUuid>& components,
                                     const std::function<bool(int, int)>& progress) {
    InterferenceResult result;
    std::vector<Placed> solids;
    for (size_t i = 0; i < model.components.size(); ++i) {
        const Component& c = model.components[i];
        if (!c.part || c.suppressed || (components.isEmpty() ? c.hidden : !components.contains(c.id))) {
            continue;
        }
        const TopLoc_Location at(c.placement.trsf());
        for (const doc::Body& body : c.part->bodies) {
            if (!body.visible || body.shape.IsNull()) {
                continue;
            }
            for (TopExp_Explorer it(body.shape, TopAbs_SOLID); it.More(); it.Next()) {
                Placed p{i, it.Current().Moved(at), {}};
                BRepBndLib::AddOptimal(p.shape, p.box, false, false);
                solids.push_back(std::move(p));
            }
        }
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

    std::map<std::pair<size_t, size_t>, Interference> byPair; // two components with several solids: one entry
    int done = 0;
    for (const auto& [i, j] : near) {
        if (progress && !progress(done++, result.pairs)) {
            result.cancelled = true;
            break;
        }
        std::optional<Interference> shared = common(solids[i], solids[j]);
        if (!shared) {
            ++result.failed;
            continue;
        }
        if (!solidOverlap(*shared)) {
            continue;
        }
        Interference& entry = byPair[std::minmax(solids[i].component, solids[j].component)];
        if (entry.volume > 0.0) {
            BRep_Builder builder;
            TopoDS_Compound both;
            builder.MakeCompound(both);
            builder.Add(both, entry.shape);
            builder.Add(both, shared->shape);
            entry.shape = both;
        } else {
            entry.shape = shared->shape;
        }
        entry.volume += shared->volume;
    }
    for (auto& [pair, entry] : byPair) {
        entry.first = model.components[pair.first].id;
        entry.second = model.components[pair.second].id;
        result.found.push_back(std::move(entry));
    }
    std::stable_sort(result.found.begin(), result.found.end(),
                     [](const Interference& a, const Interference& b) { return a.volume > b.volume; });
    spdlog::info("interference: {} pair(s) compared, {} interfere, {} failed", result.pairs, result.found.size(),
                 result.failed);
    return result;
}

} // namespace bl::assembly
