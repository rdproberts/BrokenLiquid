// Long modelling operations (kernel::setStopCheck): Esc stops them, and the window says they are running.
// The rebuild runs on the window's own thread, so nothing is painted meanwhile but what is painted here.

#include "ui/LongOperations.h"

#include "core/ProcessInfo.h"
#include "kernel/Features.h"

#include <QApplication>
#include <QMainWindow>
#include <QPointer>
#include <QStatusBar>
#include <QThread>
#include <QTimer>

namespace bl::ui {
namespace {

// Shorter operations are neither shown nor stopped. An Esc pressed to cancel a command is up again by
// then, so it cannot stop the rebuild the cancelling starts.
constexpr double kMoment = 1.0;

QPointer<QMainWindow> g_window;
bool g_shown = false; // the window's thread only

QString stillWorking() { return QCoreApplication::translate("LongOperations", "Still working… hold Esc to stop."); }

bool stopCheck(double seconds) {
    if (seconds < kMoment) {
        return false;
    }
    if (!g_shown && QThread::currentThread() == qApp->thread()) {
        // Shown until the event loop runs again: the operation, and whatever it was part of, is over.
        g_shown = true;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        if (g_window) {
            g_window->statusBar()->showMessage(stillWorking());
            g_window->statusBar()->repaint();
        }
        QTimer::singleShot(0, qApp, [] {
            QApplication::restoreOverrideCursor();
            if (g_window && g_window->statusBar()->currentMessage() == stillWorking()) {
                g_window->statusBar()->clearMessage();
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
