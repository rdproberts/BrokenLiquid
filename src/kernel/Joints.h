#pragma once

// Plate joints for laser cutting and dogbone reliefs for milling (PLAN.md 12.1).

#include "kernel/Naming.h"

#include <gp_Dir.hxx>
#include <string>

namespace bl::kernel {

// Two plates that run into each other: where they overlap is cut into `fingers` equal fingers along
// its length, which go alternately to one plate and the other. At a corner that makes a finger
// joint; where one plate's edge runs into the other's face, tabs on the one and slots through the
// other. The fingers at the ends stay on the first plate (the second with `flip`).
struct JointSizes {
    int fingers = 5;
    double clearance = 0.0; // mm: every slot this much longer than the finger that goes into it
    bool flip = false;

    bool operator==(const JointSizes&) const = default;
};

// What to cut from each plate. Null shapes and `error` when the plates do not overlap or the
// sizes do not fit; faces are named "<key>/Finger<i>.Start" and "<key>/Finger<i>.End" across the
// joint, "<key>/Joint(<plate face name>)" along it.
struct JointCuts {
    NamedShape fromFirst, fromSecond;
};
JointCuts jointCuts(const NamedShape& first, const NamedShape& second, const JointSizes& sizes,
                    const std::string& key, std::string& error);

// Dogbone reliefs: a round tool coming along `direction` cannot cut a square inside corner, so at
// every inside corner of `body` that runs along `direction` a hole of the tool's diameter is cut
// through the corner, and a square-cornered part fits the pocket. The hole's centre lies on the
// corner's bisector, its rim through the corner line. Returns the tool to cut away (faces named
// "<key>/Relief(<edge name>)"), null with `error` when there is no such corner; `corners` counts
// them, `tight` those left alone as the tool does not fit between the walls there. The tool comes from the
// side `direction` points to, and leaves pockets that open on the other side only, unless `bothSides`.
NamedShape dogboneTool(const NamedShape& body, const gp_Dir& direction, bool bothSides, double toolDiameter,
                       const std::string& key, int& corners, int& tight, std::string& error);

} // namespace bl::kernel
