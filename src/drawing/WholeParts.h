#pragma once

// What a section of an assembly leaves whole when the cut runs along it: screws, nuts, washers, pins and shafts, by
// the custom of technical drawing (ISO 128-50, ASME Y14.3).

#include "assembly/AssemblyModel.h"
#include "kernel/Naming.h"

#include <gp_Pln.hxx>

#include <vector>

namespace bl::drawing {

// For each body of the assembly as one part (its faces named "<component>|..."), whether `plane` runs along it and it
// is one of those.
std::vector<char> leftWhole(const assembly::AssemblyModel& assembly, const std::vector<kernel::NamedShape>& bodies, const gp_Pln& plane);

} // namespace bl::drawing
