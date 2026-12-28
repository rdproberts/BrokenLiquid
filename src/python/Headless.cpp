#include "python/Headless.h"

#include "core/CrashHandler.h"
#include "core/Paths.h"
#include "python/Host.h"
#include "python/Interpreter.h"

#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_Printer.hxx>

#include <spdlog/sinks/null_sink.h>
#include <spdlog/spdlog.h>

#include <QByteArray>

#ifdef _WIN32
#    include <windows.h>
#else
#    include <cstdio>
#endif

namespace bl::python {

void print(const QString& text, bool error) {
#ifdef _WIN32
    const DWORD which = error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE;
    HANDLE out = GetStdHandle(which);
    if (!out || out == INVALID_HANDLE_VALUE) {
        // A window program: it has no console of its own, but may have been started from one.
        if (!AttachConsole(ATTACH_PARENT_PROCESS) && GetLastError() != ERROR_ACCESS_DENIED) {
            return;
        }
        out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                          nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            return;
        }
        SetStdHandle(which, out);
    }
    DWORD mode = 0, written = 0;
    if (GetConsoleMode(out, &mode)) {
        const std::wstring wide = text.toStdWString();
        for (size_t at = 0; at < wide.size(); at += written) { // a console takes only so much at once
            if (!WriteConsoleW(out, wide.data() + at, static_cast<DWORD>(std::min<size_t>(wide.size() - at, 8000)), &written, nullptr) ||
                written == 0) {
                return;
            }
        }
        return;
    }
    const QByteArray bytes = text.toUtf8();
    WriteFile(out, bytes.constData(), static_cast<DWORD>(bytes.size()), &written, nullptr);
#else
    std::fputs(text.toUtf8().constData(), error ? stderr : stdout);
#endif
}

void allowNoDisplay() {
#ifdef Q_OS_LINUX
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM") && qEnvironmentVariableIsEmpty("DISPLAY") &&
        qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
#endif
}

void prepareHeadless() {
    crash::install(paths::crashDumpDir());
    // Standard output belongs to the program's results.
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_Printer));
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("headless", std::make_shared<spdlog::sinks::null_sink_mt>()));
}

int runHeadless(const QString& script, const QStringList& arguments, const QStringList& params) {
    Interpreter& python = Interpreter::instance();
    HeadlessHost host;
    python.setHost(&host);
    python.setOutput([](const QString& text, bool error) { print(text, error); });
    const int code = python.runFile(script, arguments, params);
    python.shutdown(); // before its documents go
    python.setHost(nullptr);
    return code;
}

} // namespace bl::python
