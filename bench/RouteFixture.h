#pragma once

#include "assembly/Context.h"
#include "doc/Rebuild.h"
#include "doc/Route.h"
#include "electrical/RouteDraft.h"
#include "route/Path.h"

namespace bl::bench {

// Parallel leads, each with two pins and five clips. The first clip we move belongs to the first lead.
inline doc::PartModel leads(int count = 50) {
    doc::PartModel m;
    for (int i = 0; i < count; ++i) {
        auto graph = std::make_shared<doc::RouteGraph>();
        auto& wire = graph->wires.emplace_back();
        wire.diameter = 2;
        wire.name = QStringLiteral("Lead");
        auto& segment = graph->segments.emplace_back();
        segment.wires.push_back(wire.id);
        segment.radius = 5;
        for (int j = 0; j <= 6; ++j) {
            auto& guide = m.features.emplace_back();
            guide.name = QStringLiteral("Guide%1").arg(i * 7 + j);
            guide.type = doc::FeatureType::Connection;
            auto& p = guide.connection;
            p.at.x = 50.0 * j;
            p.at.y = 10.0 * i;
            p.out.along = {j == 6 ? -1.0 : 1.0, 0, 0};
            auto& node = graph->nodes.emplace_back();
            node.connection = guide.id;
            if (j == 0 || j == 6) {
                node.kind = doc::RouteNode::Kind::Pin;
                node.pin = QStringLiteral("1");
            } else {
                node.kind = doc::RouteNode::Kind::Clip;
                p.kind = doc::ConnectionKind::Clip;
            }
            segment.nodes.push_back(node.id);
        }
        auto& f = m.features.emplace_back();
        f.name = QStringLiteral("Route%1").arg(++m.routeCount);
        f.type = doc::FeatureType::Route;
        f.route = graph;
        f.body = segment.id;
    }
    doc::rebuild(m);
    return m;
}

inline assembly::AssemblyModel cutHarness() {
    assembly::AssemblyModel model;
    model.components.emplace_back().part = std::make_shared<doc::PartModel>(leads());
    return model;
}

inline void shiftClip(doc::PartModel& m) {
    auto before = m;
    m.features[3].connection.at.z += 6;
    doc::rebuild(m, &before);
}

inline bool leadsFollowed(const doc::PartModel& m) {
    if (m.bodies.size() != 50) return false;
    for (size_t i = 0; i < 50; ++i) {
        const auto& f = m.features[8 * i + 7];
        if (!f.routed || f.state != doc::FeatureState::Ok) return false;
        const auto& path = *f.routed->paths.first();
        if (i == 0 ? path.length <= 300 : std::abs(path.length - 300) > 1e-6) return false;
        const route::Vector clip(150, 10.0 * i, i ? 0 : 6);
        if ((path.nearest(clip).point - clip).norm() > 1e-6) return false;
    }
    return true;
}

// One terminal strip on the moving side of a lid, with independent wires
// from fixed stations on the chassis. All the wire ends move in one edit.
inline assembly::AssemblyModel wiredLid(int count = 200) {
    assembly::AssemblyModel a;
    a.components.resize(2);
    auto& lid = a.components[0];
    lid.name = QStringLiteral("Lid");
    lid.placement.position.SetX(100);
    auto strip = std::make_shared<doc::PartModel>();
    auto& pins = strip->features.emplace_back();
    pins.type = doc::FeatureType::Connection;
    pins.name = QStringLiteral("Socket");
    pins.connection.out.along = {-1, 0, 0};
    pins.connection.perRow = count;
    pins.connection.corner.z = 3.0 * (count - 1);
    for (int i = 0; i < count; ++i) pins.connection.pins.push_back({{}, QStringLiteral("P%1").arg(i)});
    doc::rebuild(*strip);
    lid.part = strip;
    lid.fileId = strip->fileId;
    auto& owner = a.components[1];
    owner.name = QStringLiteral("Harness");
    auto harness = std::make_shared<doc::PartModel>();
    owner.part = harness;
    owner.fileId = harness->fileId;
    auto& f = harness->features.emplace_back();
    f.type = doc::FeatureType::Route;
    f.name = QStringLiteral("Route1");
    auto graph = std::make_shared<doc::RouteGraph>();
    for (int i = 0; i < count; ++i) {
        auto& r = harness->external.emplace_back();
        r.kind = doc::ExternalReference::Kind::Route;
        r.assembly = a.fileId;
        r.feature = f.id;
        r.owner = owner.id;
        r.source = lid.id;
        r.sourceFile = lid.fileId;
        r.datum.feature = pins.id;
        auto& w = graph->wires.emplace_back();
        w.diameter = 1.5;
        auto& segment = graph->segments.emplace_back();
        segment.wires.push_back(w.id);
        auto& start = graph->nodes.emplace_back();
        start.at.SetZ(3.0 * i);
        segment.nodes.push_back(start.id);
        auto& end = graph->nodes.emplace_back();
        end.kind = doc::RouteNode::Kind::Pin;
        end.pin = QString::number(i + 1);
        end.link = r.id;
        end.connection = pins.id;
        segment.nodes.push_back(end.id);
    }
    f.route = graph;
    assembly::refreshReferences(a);
    return a;
}

inline void openLid(assembly::AssemblyModel& a) {
    a.components.front().placement.position.SetX(125);
    assembly::refreshReferences(a);
}

inline bool lidFollowed(const assembly::AssemblyModel& a) {
    const auto& harness = *a.components.back().part;
    const auto& f = harness.features.front();
    if (harness.bodies.size() != 200 || !f.routed || f.routed->paths.size() != 200) return false;
    for (const auto& path : f.routed->paths)
        if (std::abs(path->length - 125) > 1e-6) return false;
    return true;
}

// Four groups of wires leave the same plug. Each pass along the trunk
// carries one group fewer. Dimensions here are synthetic test inputs.
inline doc::RouteGraph branches(int group = 1) {
    doc::RouteGraph g;
    for (int i = 0; i < 4 * group; ++i) {
        auto& w = g.wires.emplace_back();
        w.name = QStringLiteral("W%1").arg(i + 1);
        w.diameter = 2;
        w.fixedBend = 10;
    }
    for (int i = 0; i < 5; ++i) {
        auto& n = g.nodes.emplace_back();
        n.at = {100. * i, 0, 0};
        if (i && i < 4) n.kind = doc::RouteNode::Kind::Junction;
    }
    const auto run = [&](int a, int b, int first, int last) {
        auto& s = g.segments.emplace_back();
        s.smooth = false;
        s.nodes = {g.nodes[a].id, g.nodes[b].id};
        for (int i = first; i < last; ++i) s.wires.push_back(g.wires[i].id);
    };
    for (int i = 0; i < 4; ++i) run(i, i + 1, i * group, 4 * group);
    for (int i = 0; i < 3; ++i) {
        g.nodes.emplace_back().at = {100. * (i + 1) + 50., i == 1 ? -80. : 80., 0};
        run(i + 1, i + 5, i * group, (i + 1) * group);
    }
    return g;
}

inline assembly::AssemblyModel branchedHarness() {
    assembly::AssemblyModel a;
    a.components.resize(2);
    auto& holder = a.components.front();
    holder.name = "Clip";
    auto part = std::make_shared<doc::PartModel>();
    auto& clip = part->features.emplace_back();
    clip.type = doc::FeatureType::Connection;
    clip.connection.kind = doc::ConnectionKind::Clip;
    clip.connection.out.along = {1, 0, 0};
    doc::rebuild(*part);
    holder.part = part;
    holder.fileId = part->fileId;
    holder.placement.position.SetX(50);
    auto& owner = a.components.back();
    owner.name = "Harness";
    auto harness = std::make_shared<doc::PartModel>();
    owner.part = harness;
    owner.fileId = harness->fileId;
    auto& f = harness->features.emplace_back();
    f.type = doc::FeatureType::Route;
    f.name = "Route1";
    auto& r = harness->external.emplace_back();
    r.kind = doc::ExternalReference::Kind::Route;
    r.assembly = a.fileId;
    r.feature = f.id;
    r.owner = owner.id;
    r.source = holder.id;
    r.sourceFile = holder.fileId;
    r.datum.feature = clip.id;
    auto graph = std::make_shared<doc::RouteGraph>(branches(10));
    auto& guide = graph->nodes.emplace_back();
    guide.link = r.id;
    guide.kind = doc::RouteNode::Kind::Clip;
    guide.connection = clip.id;
    auto& s = graph->segments.front();
    s.nodes.insert(s.nodes.begin() + 1, guide.id);
    f.body = s.id;
    f.route = graph;
    assembly::refreshReferences(a);
    return a;
}

inline bool dragHarness(const assembly::AssemblyModel& a) {
    for (int i = 1; i <= 30; ++i) {
        auto frame = a;
        frame.components.front().placement.position.SetZ(i * .2);
        assembly::previewRoutes(frame);
        if (frame.explodeLines.size() != 8 || !frame.components.back().part->bodies.empty()) return false;
    }
    return true;
}

inline bool rebuildHarness(assembly::AssemblyModel& a) {
    a.components.front().placement.position.SetZ(6);
    assembly::refreshMovingRoutes(a);
    const auto& m = *a.components.back().part;
    const auto& f = m.features.front();
    return m.bodies.size() == 1 && f.routed && f.routed->ways.size() == 40 &&
           f.routed->paths.value(f.route->segments.front().id)->length > 100;
}

inline electrical::RouteDraft cableDraft() {
    electrical::RouteDraft d;
    d.choose(QStringLiteral("UL 1007 24 AWG"), 40);
    for (int i = 0; i <= 10; ++i) d.points.emplace_back().node.at.SetX(40. * i);
    return d;
}

inline bool moveCablePoint(electrical::RouteDraft& d) {
    for (int frame = 1; frame <= 30; ++frame) {
        if (!d.drag(5, {200, .5 * frame, 0})) return false;
        const auto path = d.preview();
        if (!(path.length > 400) || path.polyline(.1).size() < 3) return false;
    }
    return d.wires.size() == 40 && d.points[5].node.at.Y() == 15;
}

} // namespace bl::bench
