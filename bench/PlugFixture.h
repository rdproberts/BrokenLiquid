#pragma once

#include "assembly/AssemblyRebuild.h"
#include "assembly/Plug.h"
#include "bench/ConnectorFixture.h"
#include "doc/Rebuild.h"

namespace bl::bench {

// A board socket and a flying plug, both well away from the origin.
inline assembly::AssemblyModel connectorPair(int count = 20) {
    assembly::AssemblyModel m;
    for (bool socket : {true, false}) {
        auto p = std::make_shared<doc::PartModel>();
        p->features.push_back(Header{count, 1}.connection());
        auto& d = p->electrical;
        d.spec.kind = socket ? "socket" : "plug";
        d.spec.series = "Bench";
        d.number = socket ? "B1" : "H1";
        d.spec.matingNumber = socket ? "H1" : "B1";
        d.maker = "Field";
        doc::rebuild(*p);
        auto& c = m.components.emplace_back();
        c.file = c.name = d.number;
        c.fixed = socket;
        c.part = c.opened = p;
        c.placement.position = socket ? gp_XYZ(-10, 50, 12) : gp_XYZ(22, -42, 95);
        c.placement.rotation = gp_Quaternion(gp_Vec(2, 3, 5), socket ? 1.8 : -0.57);
    }
    return m;
}

inline void joinPair(assembly::AssemblyModel& m) {
    assembly::plug(m, m.components[1].id, m.components[0].id);
    assembly::solve(m);
}

inline bool joinedPair(const assembly::AssemblyModel& m) {
    return m.mates.size() == 1 && m.mates[0].state == assembly::MateState::Ok &&
           m.mates[0].contacts.size() == 20 && m.components[1].freedom == 0;
}
} // namespace bl::bench
