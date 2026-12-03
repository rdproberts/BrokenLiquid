#include "core/ProcessInfo.h"

#ifdef _WIN32
#include <windows.h>
// psapi.h must follow windows.h
#include <psapi.h>
#endif

namespace bl::process {

double secondsSinceStart() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user, now;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        return 0.0;
    }
    GetSystemTimePreciseAsFileTime(&now);
    auto ticks = [](const FILETIME& t) { // 100 ns units
        return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    return static_cast<double>(ticks(now) - ticks(created)) * 1e-7;
#else
    return 0.0;
#endif
}

MemoryUse memoryUse() {
    MemoryUse use;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof counters;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             sizeof counters)) {
        use.workingSetMB = static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
        use.privateMB = static_cast<double>(counters.PrivateUsage) / (1024.0 * 1024.0);
    }
#endif
    return use;
}

bool escapeHeld() {
#ifdef _WIN32
    if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) == 0) {
        return false;
    }
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
#else
    return false;
#endif
}

bool markRunning() {
#ifdef _WIN32
    static HANDLE mutex = nullptr; // Windows lets go of it when the process ends, however it ends
    if (!mutex) {
        mutex = CreateMutexW(nullptr, FALSE, L"BrokenLiquid.Running"); // AppMutex in installer/BrokenLiquid.iss
        return mutex && GetLastError() != ERROR_ALREADY_EXISTS;
    }
#endif
    return true;
}

} // namespace bl::process
