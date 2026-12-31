#pragma once

#include "assembly/AssemblyModel.h"

namespace bl::assembly {

// The socket stays put. Throws before changing the assembly if they cannot mate.
QUuid plug(AssemblyModel& model, QUuid moving, QUuid socket);
void unplug(AssemblyModel& model, QUuid component);
QString plugProblem(const AssemblyModel& model, const Mate& mate);
} // namespace bl::assembly
