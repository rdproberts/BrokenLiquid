#include "core/CrashHandler.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <intrin.h>
#include <windows.h>
// dbghelp.h must follow windows.h
#include <dbghelp.h>
#else
#include <cstdio>
#include <cstring>
#include <ctime>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bl::crash {
namespace fs = std::filesystem;

namespace {

constexpr size_t kKeep = 10;        // dumps
constexpr size_t kLogLines = 200;   // beside each
const char* const kSeen = "seen";   // its time: when reports were last shown

std::vector<fs::path> dumpsIn(const fs::path& dir) {
    std::vector<fs::path> dumps;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".dmp" || it->path().extension() == ".crash") {
            dumps.push_back(it->path());
        }
    }
    std::sort(dumps.begin(), dumps.end()); // the names begin with the time
    return dumps;
}

} // namespace

#ifdef _WIN32
namespace {

wchar_t g_dumpDir[MAX_PATH] = {};
std::atomic<bool> g_crashing{false};

struct Request {
    EXCEPTION_POINTERS* info = nullptr;
    DWORD thread = 0;
};

DWORD WINAPI writeDump(void* argument) {
    const auto& request = *static_cast<const Request*>(argument);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t file[MAX_PATH];
    swprintf_s(file, L"%s\\BrokenLiquid-%04u%02u%02u-%02u%02u%02u.dmp", g_dumpDir, t.wYear, t.wMonth, t.wDay,
               t.wHour, t.wMinute, t.wSecond);
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = request.thread;
        mei.ExceptionPointers = request.info;
        mei.ClientPointers = FALSE;
        const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory);
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h, type, &mei, nullptr, nullptr);
        CloseHandle(h);
    }
    return 0;
}

void report(EXCEPTION_POINTERS* info) {
    if (g_crashing.exchange(true)) {
        Sleep(INFINITE); // a second thread: the first one writes, then the process ends
    }
    // From a thread of its own: after a stack overflow there is no room left on this one.
    Request request{info, GetCurrentThreadId()};
    if (HANDLE writer = CreateThread(nullptr, 1 << 20, writeDump, &request, 0, nullptr)) {
        WaitForSingleObject(writer, 30000);
        CloseHandle(writer);
    }
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
        return;
    }
    try {
        spdlog::critical("crash 0x{:08X}; a minidump is in the crash folder",
                         static_cast<unsigned>(info->ExceptionRecord->ExceptionCode));
        spdlog::default_logger()->flush();
    } catch (...) {
    }
}

LONG WINAPI onUnhandledException(EXCEPTION_POINTERS* info) {
    report(info);
    return EXCEPTION_EXECUTE_HANDLER;
}

// For ends without an exception: the place they were noticed at.
[[noreturn]] void reportHere(const char* what) {
    try {
        spdlog::critical("{}", what);
    } catch (...) {
    }
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = 0xE0424C00; // "BL"
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
    record.ExceptionAddress = _ReturnAddress();
    EXCEPTION_POINTERS info{&record, &context};
    report(&info);
    TerminateProcess(GetCurrentProcess(), 3);
    std::abort(); // not reached
}

[[noreturn]] void onTerminate() {
    std::string what = "terminate() was called";
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& known) {
            what = std::string("nobody caught an exception: ") + known.what();
        } catch (...) {
            what = "nobody caught an exception of an unknown kind";
        }
    }
    reportHere(what.c_str());
}

void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    reportHere("the C runtime was given an invalid parameter");
}

void onPureCall() { reportHere("a pure virtual function was called"); }

} // namespace
#endif

#ifndef _WIN32
namespace {

// Linux and macOS: a crash writes BrokenLiquid-<timestamp>.crash, the signal and where it happened (the stack),
// and then ends as it would have (with a core dump, where those are kept). Only what may be done in a
// signal handler is done there: what it needs is ready before.
char g_dumpDir[4096] = {};
char g_what[512] = {};          // why terminate() was called
volatile std::sig_atomic_t g_crashing = 0;
constexpr int kFaults[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};

const char* nameOf(int signal) { // "SEGV"
#ifdef __APPLE__
    return sys_signame[signal];
#else
    return sigabbrev_np(signal);
#endif
}

void put(int fd, const char* text) {
    for (std::size_t left = std::strlen(text); left > 0;) {
        const ssize_t written = ::write(fd, text, left);
        if (written <= 0) {
            return;
        }
        text += written;
        left -= static_cast<std::size_t>(written);
    }
}

void onFault(int signal, siginfo_t* info, void*) {
    if (g_crashing) { // a second thread: the first one writes, then the process ends
        for (;;) {
            pause();
        }
    }
    g_crashing = 1;
#ifdef __APPLE__
    // SA_RESETHAND is lost once the handler has been saved and put back (kernel/Faults.h): macOS leaves it out of
    // what sigaction() tells. The fault would come back here and wait above for ever.
    std::signal(signal, SIG_DFL);
#endif
    const std::time_t now = std::time(nullptr);
    std::tm t{};
    localtime_r(&now, &t);
    char file[sizeof g_dumpDir + 64];
    std::snprintf(file, sizeof file, "%s/BrokenLiquid-%04d%02d%02d-%02d%02d%02d.crash", g_dumpDir, t.tm_year + 1900, t.tm_mon + 1,
                  t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    if (const int fd = ::open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); fd >= 0) {
        char line[256];
        std::snprintf(line, sizeof line, "BrokenLiquid crashed: signal %d (%s), address %p\n", signal, nameOf(signal),
                      info ? info->si_addr : nullptr);
        put(fd, line);
        if (g_what[0]) {
            put(fd, g_what);
            put(fd, "\n");
        }
        put(fd, "\nWhere (each line: program or library, place in it):\n");
        void* frames[128];
        backtrace_symbols_fd(frames, backtrace(frames, 128), fd);
        ::close(fd);
    }
    // SA_RESETHAND has put back what the signal does by default: return to the fault, or send it again.
    if (signal == SIGABRT || (info && info->si_code <= 0)) {
        raise(signal);
    }
}

[[noreturn]] void onTerminate() {
    std::string what = "terminate() was called";
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& known) {
            what = std::string("nobody caught an exception: ") + known.what();
        } catch (...) {
            what = "nobody caught an exception of an unknown kind";
        }
    }
    std::snprintf(g_what, sizeof g_what, "%s", what.c_str());
    try {
        spdlog::critical("{}", what);
        spdlog::default_logger()->flush();
    } catch (...) {
    }
    std::abort();
}

} // namespace
#endif

void install(const fs::path& dumpDir) {
#ifdef _WIN32
    std::error_code ec;
    fs::create_directories(dumpDir, ec);
    wcsncpy_s(g_dumpDir, dumpDir.wstring().c_str(), _TRUNCATE);
    SetUnhandledExceptionFilter(onUnhandledException);
    std::set_terminate(onTerminate);
    _set_invalid_parameter_handler(onInvalidParameter);
    _set_purecall_handler(onPureCall);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, [](int) { reportHere("abort() was called"); });
    ULONG room = 64 * 1024; // what is kept free for the filter after a stack overflow
    SetThreadStackGuarantee(&room);
#else
    std::error_code ec;
    fs::create_directories(dumpDir, ec);
    std::snprintf(g_dumpDir, sizeof g_dumpDir, "%s", dumpDir.c_str());
    void* warm[1];
    backtrace(warm, 1); // loads what backtrace needs now, not in the handler
    static std::vector<char> altStack(256 * 1024); // after a stack overflow there is no room left on the stack
    stack_t alt{};
    alt.ss_sp = altStack.data();
    alt.ss_size = altStack.size();
    sigaltstack(&alt, nullptr);
    struct sigaction action{};
    action.sa_sigaction = onFault;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&action.sa_mask);
    for (const int signal : kFaults) {
        sigaction(signal, &action, nullptr);
    }
    std::set_terminate(onTerminate);
#endif
}

std::vector<fs::path> newReports(const fs::path& dumpDir, const fs::path& logFile) {
    std::vector<fs::path> dumps = dumpsIn(dumpDir);
    std::error_code ec;
    while (dumps.size() > kKeep) {
        fs::remove(dumps.front(), ec);
        fs::remove(fs::path(dumps.front()).replace_extension(".txt"), ec);
        dumps.erase(dumps.begin());
    }
    const fs::file_time_type seen = fs::exists(dumpDir / kSeen, ec) ? fs::last_write_time(dumpDir / kSeen, ec) : fs::file_time_type::min();
    std::erase_if(dumps, [&](const fs::path& dump) { return fs::last_write_time(dump, ec) <= seen; });
    if (dumps.empty()) {
        return dumps;
    }
    // The run that crashed was the last to write to the log.
    const fs::path text = fs::path(dumps.back()).replace_extension(".txt");
    if (!fs::exists(text, ec)) {
        std::deque<std::string> lines;
        std::ifstream in(logFile);
        for (std::string line; std::getline(in, line);) {
            lines.push_back(std::move(line));
            if (lines.size() > kLogLines) {
                lines.pop_front();
            }
        }
        std::ofstream out(text);
        out << "The last lines of BrokenLiquid's log before it crashed. They may name your files.\n\n";
        for (const std::string& line : lines) {
            out << line << '\n';
        }
    }
    return dumps;
}

void markSeen(const fs::path& dumpDir) {
    std::error_code ec;
    if (fs::exists(dumpDir, ec)) {
        std::ofstream(dumpDir / kSeen, std::ios::trunc) << "The crash reports up to this file's date have been shown.\n";
    }
}

void crashOnPurpose(const char* kind) {
    const std::string k = kind;
    if (k == "throw") {
        throw std::runtime_error("a crash on purpose");
    }
    if (k == "abort") {
        std::abort();
    }
    if (k == "stack") {
        struct Deeper {
            static int go(volatile int* above) {
                volatile int here[4096];
                here[0] = above ? above[0] + 1 : 0;
                return here[0] < 0 ? 0 : go(here) + here[0]; // deeper until there is no room
            }
        };
        std::exit(Deeper::go(nullptr));
    }
    if (k == "virtual") {
        struct Base {
            Base() { indirect(); }
            virtual ~Base() = default;
            virtual void pure() = 0;
            void indirect() { pure(); }
        };
        struct Made : Base {
            void pure() override {}
        };
        Made made;
        return;
    }
    volatile int* nowhere = nullptr;
    *nowhere = 1;
}

} // namespace bl::crash
