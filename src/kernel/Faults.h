#pragma once

// A geometry operation can fault (read through a reference that is not there) instead of reporting an
// error. While a FaultsAsExceptions is alive, such a fault on this thread becomes a C++ exception, so
// the operation fails with a message instead of the program ending. On Windows the file that catches
// it has to be built with /EHa (CMakeLists.txt); others use catchingFaults(), which is. Elsewhere the
// geometry kernel's signal handlers jump back to the OCC_CATCH_SIGNALS of the caller, which throws an
// OSD_Signal. That jump goes past every `catch` and destructor on the way: what has to be put back after
// a fault is put back by catchingFaults(), and whoever wants to go on after one calls that.

#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef _MSC_VER
#include <eh.h>
#else
#include <OSD.hxx>
#include <array>
#include <csignal>
#include <mutex>
#endif

namespace bl::kernel {

struct GeometryFault : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class FaultsAsExceptions {
public:
#ifdef _MSC_VER
    FaultsAsExceptions() : m_previous(_set_se_translator(&translate)) {}
    ~FaultsAsExceptions() { _set_se_translator(m_previous); }
    static bool overflowed() { return std::exchange(s_overflow, false); } // the last fault ran out of stack
#else
    // Signal handlers belong to the whole process: the kernel's are there while any guard is alive, and
    // what was there before comes back after the last one (a crash elsewhere stays a crash, with its
    // core dump). Ctrl+C and hang-ups are left as they were.
    FaultsAsExceptions() {
        const std::lock_guard lock(s_mutex);
        if (s_users++ == 0) {
            for (std::size_t i = 0; i < kSignals.size(); ++i) {
                sigaction(kSignals[i], nullptr, &s_before[i]);
            }
            OSD::SetSignal(OSD_SignalMode_Set, false); // no floating point traps
            for (std::size_t i = kFaults; i < kSignals.size(); ++i) {
                sigaction(kSignals[i], &s_before[i], nullptr);
            }
        }
    }
    ~FaultsAsExceptions() {
        const std::lock_guard lock(s_mutex);
        if (--s_users == 0) {
            for (std::size_t i = 0; i < kFaults; ++i) {
                sigaction(kSignals[i], &s_before[i], nullptr);
            }
        }
    }
#endif
    FaultsAsExceptions(const FaultsAsExceptions&) = delete;
    FaultsAsExceptions& operator=(const FaultsAsExceptions&) = delete;

private:
#ifdef _MSC_VER
    static void translate(unsigned int code, struct _EXCEPTION_POINTERS*);
    static inline thread_local bool s_overflow = false;
    _se_translator_function m_previous;
#else
    // The faults first; the others are what OSD::SetSignal sets too.
    static constexpr std::array<int, 8> kSignals{SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGHUP, SIGINT, SIGQUIT, SIGSYS};
    static constexpr std::size_t kFaults = 4;
    static inline std::mutex s_mutex;
    static inline int s_users = 0;
    static inline std::array<struct sigaction, kSignals.size()> s_before{};
#endif
};

// Runs `work`; false, with what happened, when it faulted. Exceptions pass through.
bool catchingFaults(const std::function<void()>& work, std::string* what);

} // namespace bl::kernel
