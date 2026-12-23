#pragma once

// What the running process has used: time since it started and memory (the app's --bench mode,
// PLAN.md 11.3), and whether the user wants it to stop.

#include <cstdint>
#include <string>
#include <thread>

namespace bl::process {

// Seconds since the operating system created this process (loading its DLLs included).
double secondsSinceStart();

struct MemoryUse {
    double workingSetMB = 0.0; // resident in RAM (what the task manager shows)
    double privateMB = 0.0;    // committed to this process alone
};
MemoryUse memoryUse();

// The processor time (s) a running thread (std::thread::native_handle()) has had. Unlike the clock it does not run on
// while others are served.
double threadSeconds(std::thread::native_handle_type thread);

// Text that is not Unicode, in the code page the user's programs write such text in.
std::wstring fromUserCodePage(const std::string& bytes);

// Whether Escape is held down while one of this process's windows is in front. From any thread, also
// while the window's is busy: a script is stopped with it.
bool escapeHeld();

// A message to a window (MSG*) about the end of the Windows session: shutting down, signing out, or an
// installer that wants the app closed.
enum class SessionMessage {
    None,
    Asks,    // whether it may end; the answer is the message's result
    Insists, // it will end whatever the answer
    Ends,    // the process is stopped right after this message
    GoesOn,  // it does not end after all
};
SessionMessage sessionMessage(const void* message);
// What Windows tells the user when the window's answer was no; empty: nothing any more.
void setShutdownReason(std::uintptr_t window, const wchar_t* reason);

// Marks the app as running: the installer looks for it before it replaces the programs. False if
// another instance of the same user has done so already.
bool markRunning();
// Takes the mark away again: for an update, whose installer waits for this process to end.
void unmarkRunning();

} // namespace bl::process
