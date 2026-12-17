#pragma once

#include "kernel/Naming.h"

#include <TopoDS_Edge.hxx>

#include <string>
#include <vector>

namespace bl::kernel {

// Setback corners (PLAN.md 12.1). Where three or more of `edges` (edges of `original`) meet, the
// rounded corner of `filleted` is cut back to a ball of `distance` round the vertex and the opening
// is closed by one patch that runs on smoothly into every face round it. The patch is named
// "<feature>/Setback(...)", in place of the corner "<feature>/Corner(...)". Returns `filleted`
// unchanged when no three edges meet; null, with `error`, when a corner cannot be set back.
NamedShape setbackCorners(const NamedShape& original, const NamedShape& filleted,
                          const std::vector<TopoDS_Edge>& edges, double distance, const std::string& feature,
                          std::string* error = nullptr);

} // namespace bl::kernel
