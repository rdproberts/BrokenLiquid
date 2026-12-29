#include "core/ProcessInfo.h"

#ifdef _WIN32
#include <windows.h>
// psapi.h must follow windows.h
#include <psapi.h>
#else
#include <ctime>
#ifdef __APPLE__
#include <mach/mach.h>
#include <pthread.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>
#endif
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
#elif defined(__APPLE__)
    kinfo_proc process{};
    size_t size = sizeof process;
    int which[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    timeval now{};
    if (sysctl(which, 4, &process, &size, nullptr, 0) != 0 || size == 0 || gettimeofday(&now, nullptr) != 0) {
        return 0.0;
    }
    const timeval& start = process.kp_proc.p_starttime;
    return static_cast<double>(now.tv_sec - start.tv_sec) + 1e-6 * static_cast<double>(now.tv_usec - start.tv_usec);
#else
    return 0.0;
#endif
}

std::wstring fromUserCodePage(const std::string& bytes) {
#ifdef _WIN32
    // Not CP_ACP: the program itself may run with UTF-8 for one.
    DWORD page = 0;
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&page),
                    sizeof page / sizeof(wchar_t));
    page = page == 0 || page == CP_UTF8 ? 1252 : page;
    const int size = static_cast<int>(bytes.size());
    std::wstring wide(static_cast<std::size_t>(MultiByteToWideChar(page, 0, bytes.data(), size, nullptr, 0)), L'\0');
    MultiByteToWideChar(page, 0, bytes.data(), size, wide.data(), static_cast<int>(wide.size()));
    return wide;
#else
    std::wstring wide;
    for (const unsigned char c : bytes) { // Latin-1
        wide += static_cast<wchar_t>(c);
    }
    return wide;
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
#elif defined(__APPLE__)
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
        use.workingSetMB = static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
        use.privateMB = static_cast<double>(info.phys_footprint) / (1024.0 * 1024.0); // what Activity Monitor shows
    }
#endif
    return use;
}

SessionMessage sessionMessage(const void* message) {
#ifdef _WIN32
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->message == WM_QUERYENDSESSION) {
        return (msg->lParam & ENDSESSION_CRITICAL) != 0 ? SessionMessage::Insists : SessionMessage::Asks;
    }
    if (msg->message == WM_ENDSESSION) {
        return msg->wParam ? SessionMessage::Ends : SessionMessage::GoesOn;
    }
#else
    (void)message;
#endif
    return SessionMessage::None;
}

void setShutdownReason(std::uintptr_t window, const wchar_t* reason) {
#ifdef _WIN32
    if (reason && *reason) {
        ShutdownBlockReasonCreate(reinterpret_cast<HWND>(window), reason);
    } else {
        ShutdownBlockReasonDestroy(reinterpret_cast<HWND>(window));
    }
#else
    (void)window;
    (void)reason;
#endif
}

double threadSeconds(std::thread::native_handle_type thread) {
#ifdef _WIN32
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) {
        return 0.0;
    }
    const auto ticks = [](const FILETIME& t) { return static_cast<double>((static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) * 1e-7;
#elif defined(__APPLE__)
    thread_basic_info_data_t info{};
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (thread_info(pthread_mach_thread_np(thread), THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count) != KERN_SUCCESS) {
        return 0.0;
    }
    const auto seconds = [](const time_value_t& t) { return static_cast<double>(t.seconds) + 1e-6 * static_cast<double>(t.microseconds); };
    return seconds(info.user_time) + seconds(info.system_time);
#else
    clockid_t clock{};
    timespec t{};
    return pthread_getcpuclockid(thread, &clock) == 0 && clock_gettime(clock, &t) == 0 ? static_cast<double>(t.tv_sec) + 1e-9 * static_cast<double>(t.tv_nsec) : 0.0;
#endif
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

#ifdef _WIN32
namespace {
HANDLE g_running = nullptr; // Windows lets go of it when the process ends, however it ends
}
#endif

bool markRunning() {
#ifdef _WIN32
    if (!g_running) {
        g_running = CreateMutexW(nullptr, FALSE, L"BrokenLiquid.Running"); // AppMutex in installer/BrokenLiquid.iss
        return g_running && GetLastError() != ERROR_ALREADY_EXISTS;
    }
#endif
    return true;
}

void unmarkRunning() {
#ifdef _WIN32
    if (g_running) {
        CloseHandle(g_running);
        g_running = nullptr;
    }
#endif
}

} // namespace bl::process
