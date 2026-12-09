#pragma once

#include <filesystem>
#include <vector>

namespace bl::crash {

// From now on a crash of any kind (an access violation, an exception nobody caught, abort(), a stack
// overflow, a pure virtual call) writes a minidump (BrokenLiquid-<timestamp>.dmp) into `dumpDir` and
// flushes the log; on Linux, the signal and the stack as text (BrokenLiquid-<timestamp>.crash). They
// stay on this machine; nothing is uploaded.
void install(const std::filesystem::path& dumpDir);

// Reports of crashes that have not been shown to the user yet, oldest first. For each dump the last
// lines that `logFile` has of that run are put beside it (same name, .txt). Call before the log of
// this run starts. Keeps the latest few dumps and deletes the rest.
std::vector<std::filesystem::path> newReports(const std::filesystem::path& dumpDir, const std::filesystem::path& logFile);
// The reports have been shown.
void markSeen(const std::filesystem::path& dumpDir);

// Crashes on purpose, to try all this: "access", "throw", "abort", "stack" or "virtual".
void crashOnPurpose(const char* kind);

} // namespace bl::crash
