#pragma once

// Standard screw threads for modelled threads (PLAN.md §12.1): ISO metric coarse and fine, unified
// coarse and fine (UNC, UNF) and parallel pipe threads (BSPP, "G"). All values in mm.

#include "kernel/Threads.h"

#include <QString>

#include <optional>
#include <span>

namespace bl::doc {

enum class ThreadFamily { MetricCoarse, MetricFine, UnifiedCoarse, UnifiedFine, Pipe };
inline constexpr int kThreadFamilies = 5;

struct ThreadSpec {
    const char* name; // "M6x1", "1/4-20 UNC", "G1/4"
    double major, pitch, tapDrill;
};

std::span<const ThreadSpec> threadSpecs(ThreadFamily family);
const ThreadSpec* findThreadSpec(ThreadFamily family, const QString& name);
// The family a size is in, searching every one: nullopt for a name in none.
std::optional<ThreadFamily> familyOf(const QString& name);
// The thread a person means: "M6x1" and "1/4-20 UNC", and also "M6", "m6 x 1", "1/4", "1/4-20" and "G 1/4".
// The coarse thread of a size that is given without its pitch. Null if there is none.
struct NamedThread {
    ThreadFamily family;
    const ThreadSpec* spec;
};
std::optional<NamedThread> threadNamed(const QString& name);
// "Metric", "Metric fine", "UNC", "UNF", "Pipe (BSPP)".
QString familyName(ThreadFamily family);
// The 60° form of the ISO metric and unified threads, or the 55° Whitworth form of pipe threads,
// at the given diameter and pitch.
kernel::ThreadForm threadForm(ThreadFamily family, double major, double pitch);
// The size of a family that best suits a cylinder of `diameter`: a shaft's is the thread's major
// diameter, a hole's about its minor one (a tap drill). Null when none is near.
const ThreadSpec* nearestThreadSpec(ThreadFamily family, double diameter, bool internal);

} // namespace bl::doc
