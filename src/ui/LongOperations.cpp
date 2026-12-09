// Long modelling operations (kernel::setStopCheck): Esc stops them, and the window says they are running.
// The rebuild runs on the window's own thread, so nothing is painted meanwhile.

#include "ui/LongOperations.h"

#include "core/ProcessInfo.h"
#include "kernel/Features.h"

#include <QApplication>
#include <QMainWindow>
#include <QPointer>
#include <QThread>
#include <QTimer>

namespace bl::ui {
namespace {

// Shorter operations are neither shown nor stopped. An Esc pressed to cancel a command is up again by
// then, so it cannot stop the rebuild the cancelling starts.
constexpr double kMoment = 1.0;

QPointer<QMainWindow> g_window;
bool g_shown = false; // the window's thread only

// Put before the window's title: the system draws the title bar itself. Nothing of the window may be
// painted in the middle of an operation. Repainting the status bar did that: it painted every part of
// the window waiting to be painted, the 3D view too, which then handled mouse moves while the
// operation was under way and crashed afterwards.
QString notePrefix() {
    return QCoreApplication::translate("LongOperations", "Still working… hold Esc to stop") + QStringLiteral(" — ");
}

bool stopCheck(double seconds) {
    if (seconds < kMoment) {
        return false;
    }
    if (QThread::currentThread() == qApp->thread() && !g_shown) {
        // Shown until the event loop runs again: the operation, and whatever it was part of, is over.
        g_shown = true;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        if (g_window && !g_window->windowTitle().startsWith(notePrefix())) {
            g_window->setWindowTitle(notePrefix() + g_window->windowTitle());
        }
        QTimer::singleShot(0, qApp, [] {
            QApplication::restoreOverrideCursor();
            // Unless the window has had a new title since (a document opened, say).
            if (g_window && g_window->windowTitle().startsWith(notePrefix())) {
                g_window->setWindowTitle(g_window->windowTitle().mid(notePrefix().size()));
            }
            g_shown = false;
        });
    }
    return process::escapeHeld();
}

} // namespace

void watchLongOperations(QMainWindow* window) {
    g_window = window;
    kernel::setStopCheck(&stopCheck);
}

} // namespace bl::ui
