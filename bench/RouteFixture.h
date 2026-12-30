#pragma once

#include "assembly/Context.h"
#include "doc/Rebuild.h"
#include "doc/Route.h"
#include "route/Path.h"

namespace bl::bench {

// Parallel leads, each with two pins and five clips. The first clip we move belongs to the first lead.
inline doc::PartModel leads(int count = 50) {
    doc::PartModel m;
    for (int i = 0; i < count; ++i) {
        auto graph = std::make_shared<doc::RouteGraph>();
        auto& wire = graph->wires.emplace_back();
        wire.diameter = 2;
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

} // namespace bl::bench
