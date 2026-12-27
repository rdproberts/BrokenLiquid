#if !defined(_WIN32) && !defined(OCC_CONVERT_SIGNALS)
#define OCC_CONVERT_SIGNALS // as the geometry kernel is built there: without it OCC_CATCH_SIGNALS is nothing, and a fault ends the program
#endif
#ifdef _MSC_VER
#define NOMINMAX
#endif
#include "kernel/Faults.h"

#include "kernel/Features.h"

#include <OSD_Signal.hxx>
#include <Standard_ErrorHandler.hxx>

#ifdef _MSC_VER
#include <cstdio>
#include <malloc.h>
#include <windows.h>
#endif

namespace bl::kernel {
#ifdef _MSC_VER
void FaultsAsExceptions::translate(unsigned int code, struct _EXCEPTION_POINTERS*) {
    s_overflow = code == EXCEPTION_STACK_OVERFLOW;
    char text[64];
    std::snprintf(text, sizeof text, "fault 0x%08X", code);
    throw GeometryFault(text);
}
#endif

bool catchingFaults(const std::function<void()>& work, std::string* what) {
    const OperationClocks clocks;
    try {
        const FaultsAsExceptions guard;
        [&] {
            OCC_CATCH_SIGNALS // (not on Windows: nothing)
            work();
        }();
        return true;
    } catch (const GeometryFault& e) {
        *what = e.what();
    } catch (const OSD_Signal& s) {
        *what = s.what();
    }
    clocks.restore();
#ifdef _MSC_VER
    if (FaultsAsExceptions::overflowed()) {
        _resetstkoflw(); // the guard page again, or the next deep call ends the program
    }
#endif
    return false;
}

} // namespace bl::kernel
