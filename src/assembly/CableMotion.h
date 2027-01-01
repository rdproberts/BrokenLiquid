#pragma once

#include "assembly/Motion.h"

#include <limits>

namespace bl::assembly {

// An estimate at the recorded moments: every cable has the length it was cut to, less what its ends take, and
// what it does not need hangs between its guides. Nothing pulls at it. Only cables of this assembly itself,
// not those inside a sub-assembly.
struct CableSample {
    double time = 0, slack = 0, radius = std::numeric_limits<double>::infinity();
    gp_Pnt at, bend; // the guide that has moved farthest, and the tightest bend: assembly coordinates, mm
    QStringList clashes; // names of the parts
};

struct MovingCable {
    QUuid component, feature, wire;
    QString name;
    double available = 0;
    double limit = 0;    // of its bends, 0 unknown: that of a moving cable if it flexes
    bool flexes = false; // one that all of its guides carry along keeps its shape
    std::vector<CableSample> samples;
    int shortest = 0, tightest = 0; // indices of samples

    bool isShort(const CableSample& s) const { return s.slack < 0; }
    bool isTight(const CableSample& s) const { return s.radius + 1e-9 < limit; }
};

// Throws std::invalid_argument when the recording is out of date, a cable cannot follow, or `progress` says false.
std::vector<MovingCable> checkCables(const AssemblyModel& model, const Recording& recording,
                                     bool clashes = false,
                                     const std::function<bool(int, int)>& progress = {});
// Places the components and draws the estimated cables as lines in place of their solids. `display` is a copy
// of the assembly. False when the recording does not fit it.
bool showMovingCables(AssemblyModel& display, const Recording& recording, int frame);

} // namespace bl::assembly
