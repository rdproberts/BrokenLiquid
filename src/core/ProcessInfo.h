#pragma once

// What the running process has used: time since it started and memory (the app's --bench mode,
// PLAN.md 11.3).

namespace bl::process {

// Seconds since the operating system created this process (loading its DLLs included).
double secondsSinceStart();

struct MemoryUse {
    double workingSetMB = 0.0; // resident in RAM (what the task manager shows)
    double privateMB = 0.0;    // committed to this process alone
};
MemoryUse memoryUse();

} // namespace bl::process
