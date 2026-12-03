#pragma once

// What the running process has used: time since it started and memory (the app's --bench mode,
// PLAN.md 11.3), and whether the user wants it to stop.

namespace bl::process {

// Seconds since the operating system created this process (loading its DLLs included).
double secondsSinceStart();

struct MemoryUse {
    double workingSetMB = 0.0; // resident in RAM (what the task manager shows)
    double privateMB = 0.0;    // committed to this process alone
};
MemoryUse memoryUse();

// Whether Escape is held down while one of this process's windows is in front. From any thread, also
// while the window's is busy: a script is stopped with it.
bool escapeHeld();

// Marks the app as running: the installer looks for it before it replaces the programs. False if
// another instance of the same user has done so already.
bool markRunning();

} // namespace bl::process
