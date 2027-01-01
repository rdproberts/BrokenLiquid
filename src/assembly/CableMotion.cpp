#include "assembly/CableMotion.h"

#include "assembly/Context.h"
#include "assembly/Interference.h"
#include "doc/Route.h"
#include "route/Bow.h"

#include <QObject>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <algorithm>
#include <map>
#include <stdexcept>

namespace bl::assembly {
namespace {
using namespace doc;
using Lines = std::vector<std::pair<const RouteSegment*, route::Path>>;

[[noreturn]] void refuse(const QString& text) {
    throw std::invalid_argument(text.toStdString());
}
gp_Pnt point(const route::Vector& p, const gp_Trsf& world) {
    return gp_Pnt(p.x(), p.y(), p.z()).Transformed(world);
}

// The boxes of the parts that stand still in themselves, each in its own coordinates.
using Boxes = std::map<std::shared_ptr<const PartModel>, Bnd_Box>;

Bnd_Box boxOf(const Component& c, Boxes& known) {
    const auto [it, isNew] = known.try_emplace(c.part);
    if (isNew) {
        for (const auto& b : c.part->bodies)
            if (b.visible && !b.shape.IsNull())
                BRepBndLib::Add(b.shape, it->second, false);
    }
    const auto box = it->second.Transformed(c.placement.trsf());
    if (c.assembly) // another one whenever its joints move
        known.erase(it);
    return box;
}

// The parts that the estimated cable touches. This wire alone, so that a clash of its neighbour is not told of
// every wire in the loom, and only the parts near it: it is asked for every wire at every moment.
QStringList contacts(const AssemblyModel& model, const Component& owner, const Feature& feature,
                     const RouteWire& wire, const Lines& lines, Boxes& known) {
    Bnd_Box room;
    for (const auto& line : lines)
        for (const auto& p : line.second.polyline(.1))
            room.Add(point(p, owner.placement.trsf()));
    room.Enlarge(wire.diameter / 2 + .2);

    AssemblyModel near;
    near.fileId = model.fileId;
    for (const auto& c : model.components) {
        if (c.id == owner.id || (c.part && !c.suppressed && !c.hidden && !room.IsOut(boxOf(c, known))))
            near.components.push_back(c);
    }
    if (near.components.size() < 2)
        return {};
    for (auto& c : near.components) {
        const bool isOwner = c.id == owner.id;
        if (!isOwner && !std::ranges::any_of(c.part->features, [](const auto& f) { return bool(f.routed); }))
            continue;
        auto part = std::make_shared<PartModel>(*c.part);
        std::erase_if(part->bodies, [&](const Body& b) { // other cables move too: these are where they were
            const auto* f = part->feature(b.feature);
            return f && f->routed;
        });
        if (isOwner) {
            auto drawn = std::make_shared<BuiltRoute>();
            for (const auto& [segment, path] : lines) {
                Body body;
                body.feature = feature.id;
                body.shape = cableShape(*segment, path, wire);
                if (body.shape.IsNull())
                    refuse(QObject::tr("The cable cannot follow this bend. Check the guides."));
                drawn->finishes[body.id] = {};
                part->bodies.push_back(std::move(body));
            }
            part->feature(feature.id)->routed = drawn;
        }
        c.part = part;
    }
    const auto result =
        findInterferences(near, {}, {}, false, {.respectIgnored = false, .harnessesOnly = true});
    if (result.failed)
        refuse(QObject::tr("A cable clash could not be checked. Check the solids."));
    QStringList names;
    for (const auto& clash : result.found) {
        if (clash.first != owner.id && clash.second != owner.id)
            continue;
        const auto other = clash.first == owner.id ? clash.second : clash.first;
        const auto& inside = clash.first == owner.id ? clash.inside.second : clash.inside.first;
        names << near.component(other)->name + (inside.isEmpty() ? QString() : " / " + inside);
    }
    names.removeDuplicates();
    return names;
}

void inspect(const AssemblyModel& model, const Component& c, const Feature& f, double time, Boxes* clashes,
             std::vector<MovingCable>& cables, size_t& index, AssemblyModel* display) {
    auto graph = std::make_shared<RouteGraph>(*f.route);
    if (auto why = moveGuides(model, c, *graph); !why.isEmpty())
        refuse(why);
    Feature current;
    current.id = f.id;
    current.route = graph;
    BuildState state;
    state.connections = c.part->connections;
    buildRoute(current, state, c.part->routeDefaults.get(), true);
    if (!current.routed)
        refuse(current.message);
    const auto& now = *current.routed;
    const auto world = c.placement.trsf();
    const auto down = gp_Vec(0, -1, 0).Transformed(world.Inverted());
    int number = 0;
    for (const auto& wire : graph->wires) {
        ++number;
        if (index == cables.size()) {
            const auto cut = f.routed->cuts.value(wire.id);
            const auto name =
                QString("%1 / %2 / %3 %4").arg(c.name, f.name).arg(number).arg(wire.name).trimmed();
            cables.push_back({c.id, f.id, wire.id, name,
                              cut.cutLength - cut.settings.start - cut.settings.end, wire.movingBend});
        }
        auto& cable = cables[index++];
        const auto& way = now.ways.constFind(wire.id).value();
        CableSample sample;
        sample.time = time;
        sample.slack = cable.available - way.length;
        if (std::abs(sample.slack) < 1e-7)
            sample.slack = 0;
        // Slack belongs to the whole wire. Mark the guide with the most travel
        // relative to the harness, even when the wire was drawn in reverse.
        double travel = -1, longest = -1;
        size_t bow = 0;
        Lines lines;
        for (const auto& id : way.segments) {
            const auto segment = std::ranges::find(graph->segments, id, &RouteSegment::id);
            const auto& path = *now.paths.value(id);
            for (const auto& node : segment->nodes) {
                const auto p = now.nodes.value(node).at;
                const auto moved = p.Distance(f.routed->nodes.value(node).at);
                if (moved >= travel) {
                    travel = moved;
                    sample.at = p.Transformed(world);
                }
            }
            for (const auto& span : path.spans)
                if (span.kind != route::Span::Arc && span.from != span.to && span.length > longest) {
                    longest = span.length;
                    bow = lines.size();
                }
            lines.emplace_back(&*segment, path);
        }
        if (sample.slack > 0) {
            auto& p = lines.at(bow).second;
            p = route::bowed(p, p.length + sample.slack, {down.X(), down.Y(), down.Z()});
        }
        sample.bend = sample.at;
        double left = cable.available;
        size_t run = 0;
        for (const auto& line : lines) {
            const auto& path = line.second;
            if (path.tightest.radius < sample.radius) {
                sample.radius = path.tightest.radius;
                sample.bend = point(path.tightest.point, world);
            }
            if (display) {
                // A short cable cannot reach the last pin. Leave the missing
                // length as a gap rather than stretching the wire to fit.
                auto points = path.polyline(.025);
                if (line.first->nodes.front() != way.ends.at(run++))
                    std::ranges::reverse(points);
                double drawn = 0;
                for (size_t i = 1; i < points.size(); ++i)
                    drawn += (points[i] - points[i - 1]).norm();
                double remaining = drawn * std::min(1., left / path.length);
                for (size_t i = 1; i < points.size() && remaining > 1e-8; ++i) {
                    const auto delta = points[i] - points[i - 1];
                    const double length = delta.norm();
                    if (length < 1e-9)
                        continue;
                    const auto to = points[i - 1] + delta * std::min(1., remaining / length);
                    display->explodeLines.push_back({point(points[i - 1], world), point(to, world), c.id, true, wire.colour});
                    remaining -= length;
                }
                left -= path.length;
            }
        }
        if (clashes)
            sample.clashes = contacts(model, c, f, wire, lines, *clashes);
        const int frame = int(cable.samples.size());
        if (frame && sample.slack < cable.samples[cable.shortest].slack)
            cable.shortest = frame;
        if (frame && sample.radius < cable.samples[cable.tightest].radius)
            cable.tightest = frame;
        cable.samples.push_back(std::move(sample));
    }
}

void collect(const AssemblyModel& model, double time, Boxes* clashes, std::vector<MovingCable>& cables,
             AssemblyModel* display = nullptr) {
    size_t index = 0;
    for (const auto& c : model.components) {
        if (!c.part || c.suppressed || (display && c.hidden))
            continue;
        std::shared_ptr<PartModel> shown;
        for (const auto& f : c.part->features) {
            if (!f.route || f.suppressed || f.state == FeatureState::RolledBack)
                continue;
            if (!f.routed)
                refuse(QObject::tr("Rebuild %1 before checking cables.").arg(f.name));
            try {
                inspect(model, c, f, time, clashes, cables, index, display);
            } catch (const Standard_Failure&) {
                refuse(QObject::tr("Could not check %1 at %2 s. Check the bend and solids.")
                           .arg(f.name)
                           .arg(time));
            } catch (const std::exception& e) {
                refuse(QObject::tr("%1 at %2 s. %3").arg(f.name).arg(time).arg(QString::fromUtf8(e.what())));
            }
            if (display) {
                if (!shown)
                    shown = std::make_shared<PartModel>(*c.part);
                std::erase_if(shown->bodies,
                              [&](const Body& b) { return f.routed->finishes.contains(b.id); });
            }
        }
        if (shown)
            display->component(c.id)->part = std::move(shown);
    }
}

// One that keeps its length and its tightest bend is carried along as it is.
void limit(const AssemblyModel& model, MovingCable& cable) {
    const auto [least, most] = std::ranges::minmax(cable.samples, {}, &CableSample::slack);
    const auto [tight, wide] = std::ranges::minmax(cable.samples, {}, &CableSample::radius);
    cable.flexes = most.slack - least.slack > 1e-6 || wide.radius - tight.radius > 1e-6;
    if (cable.flexes)
        return;
    const auto* f = model.component(cable.component)->part->feature(cable.feature);
    const auto wire = std::ranges::find(f->route->wires, cable.wire, &RouteWire::id);
    cable.limit = requiredBend(*wire, f->routed->cuts.value(cable.wire).settings);
}
} // namespace

std::vector<MovingCable> checkCables(const AssemblyModel& model, const Recording& recording, bool clashes,
                                     const std::function<bool(int, int)>& progress) {
    if (recording.frames.empty() || outOfDate(model, recording))
        refuse(QObject::tr("Record the study again before checking cables."));
    std::vector<MovingCable> result;
    Boxes boxes;
    auto posed = model;
    const int count = int(recording.frames.size());
    for (int frame = 0; frame < count; ++frame) {
        if (progress && !progress(frame, count))
            refuse(QObject::tr("Cable check cancelled."));
        if (!placeFrame(posed, recording, frame))
            refuse(QObject::tr("The components changed. Record the study again."));
        collect(posed, recording.frames[frame].time, clashes ? &boxes : nullptr, result);
    }
    for (auto& cable : result)
        limit(model, cable);
    return result;
}

bool showMovingCables(AssemblyModel& display, const Recording& recording, int frame) {
    if (!placeFrame(display, recording, frame))
        return false;
    std::vector<MovingCable> cables;
    const auto posed = display;
    collect(posed, recording.frames[frame].time, nullptr, cables, &display);
    return true;
}

} // namespace bl::assembly
