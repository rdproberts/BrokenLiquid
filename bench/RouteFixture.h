#pragma once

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

} // namespace bl::bench
