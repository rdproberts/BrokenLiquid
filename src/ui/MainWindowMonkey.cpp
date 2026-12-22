// A robustness run (scripts/monkey.ps1): the window's commands in random order, accepted or cancelled
// at random, with clicks, drags and keys in the graphics area and the sheet between them, on the files
// given, the bench vice and a drawing. Dialogs that open are answered at random; file dialogs are Qt's
// own for the run, and always cancelled. Each step is written to the log before it runs, so a crash or
// a hang names it. Exits with 0 when every step has run.

#include "core/Paths.h"
#include "core/ProcessInfo.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/DrawingDialogs.h"
#include "ui/MainWindow.h"
#include "ui/SheetView.h"
#include "ui/SketchEditor.h"
#include "render/OcctViewer.h"

#include <QAction>
#include <QApplication>
#include <QAbstractButton>
#include <QDialog>
#include <QFileDialog>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QTabWidget>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <random>
#include <thread>

namespace bl::ui {
namespace {

// Commands that would leave the window or the test: quitting, printing (Windows' own dialog), the web,
// Explorer, the clipboard, other programs (Send to Slicer).
bool leavesTheTest(const QString& id) {
    static const char* const kAway[] = {"exit", "quit", "print", "help.updates", "help.logs", "help.assistant", "pluginFolder", "crash",
                                        "file.slicer"};
    for (const char* away : kAway) {
        if (id.contains(QLatin1String(away), Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

QWidget* graphicsOf(DocumentView* view) {
    if (!view) {
        return nullptr;
    }
    if (view->viewer()) {
        return view->viewer();
    }
    return view->sheets();
}

void mouse(QWidget* target, QEvent::Type type, const QPoint& at, Qt::MouseButton button, Qt::KeyboardModifiers keys) {
    const Qt::MouseButton changed = type == QEvent::MouseMove ? Qt::NoButton : button;
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::MouseButtons() : Qt::MouseButtons(button);
    QMouseEvent event(type, QPointF(at), target->mapToGlobal(QPointF(at)), changed, held, keys);
    QApplication::sendEvent(target, &event);
}

void key(QWidget* target, int code, Qt::KeyboardModifiers keys = Qt::NoModifier) {
    QKeyEvent press(QEvent::KeyPress, code, keys);
    QApplication::sendEvent(target, &press);
    QKeyEvent release(QEvent::KeyRelease, code, keys);
    QApplication::sendEvent(target, &release);
}

} // namespace

void MainWindow::runMonkey(unsigned seed, int steps) {
    // The steps save, delete and change whatever is open: only in a portable build, on copies.
    if (!paths::isPortable()) {
        spdlog::error("monkey: refused, the program is not portable (portable.flag beside it)");
        QTimer::singleShot(0, [] { QApplication::exit(2); });
        return;
    }
    startTesting();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs); // Windows' own would not let themselves be answered
    setWindowState(Qt::WindowNoState);
    resize(1400, 850);
    struct State {
        std::mt19937 random;
        int step = 0;
        std::atomic<int> progress{0};
        std::atomic<bool> done{false};
        std::string last;
        std::mutex lastMutex;
        std::thread watchdog;
    };
    auto state = std::make_shared<State>();
    state->random.seed(seed);
    const auto note = [state](const std::string& what) {
        {
            const std::lock_guard lock(state->lastMutex);
            state->last = what;
        }
        spdlog::info("monkey {}: {}", state->step, what);
        spdlog::default_logger()->flush();
        ++state->progress;
    };
    // A step that does not come back (a dialog of Windows' own, an endless loop) ends the run.
    state->watchdog = std::thread([state] {
        int seen = -1;
        auto since = std::chrono::steady_clock::now();
        while (!state->done) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            if (state->progress != seen) {
                seen = state->progress;
                since = std::chrono::steady_clock::now();
            } else if (std::chrono::steady_clock::now() - since > std::chrono::seconds(120)) {
                const std::lock_guard lock(state->lastMutex);
                spdlog::error("monkey: no answer for two minutes after: {}", state->last);
                spdlog::default_logger()->flush();
                std::_Exit(3);
            }
        }
    });
    state->watchdog.detach();

    // Dialogs and menus are answered while they are open: mostly cancelled, sometimes accepted.
    auto* answer = new QTimer(this);
    answer->setInterval(120);
    connect(answer, &QTimer::timeout, this, [state] {
        if (QWidget* popup = QApplication::activePopupWidget()) {
            popup->close();
        }
        if (QWidget* modal = QApplication::activeModalWidget()) {
            const std::string title = modal->windowTitle().toStdString();
            if (auto* box = qobject_cast<QMessageBox*>(modal); box && !box->buttons().isEmpty()) {
                QAbstractButton* button = box->buttons()[static_cast<int>(state->random() % box->buttons().size())];
                spdlog::info("monkey: answers '{}' with {}", title, button->text().toStdString());
                button->click();
                return;
            }
            auto* dialog = qobject_cast<QDialog*>(modal);
            const bool accept = !qobject_cast<QFileDialog*>(modal) && state->random() % 3 == 0; // files: never
            spdlog::info("monkey: {} the dialog '{}'", accept ? "accepts" : "cancels", title);
            if (dialog && accept) {
                dialog->accept();
            } else if (dialog) {
                dialog->reject();
            } else {
                modal->close();
            }
        }
    });
    answer->start();

    auto* timer = new QTimer(this);
    timer->setInterval(40);
    connect(timer, &QTimer::timeout, this, [this, state, steps, timer, note] {
        if (state->step == 0) {
            QStringList used, left;
            for (const QString& id : m_registry->ids()) {
                (leavesTheTest(id) ? left : used) << id;
            }
            spdlog::info("monkey: commands used: {}", used.join(QLatin1Char(' ')).toStdString());
            spdlog::info("monkey: commands left out: {}", left.join(QLatin1Char(' ')).toStdString());
            // The files given are open by now; the bench vice and a drawing of the first part join them.
            openDemoAssembly();
            for (DocumentView* view : views()) {
                if (view->document() && !view->base()->filePath().isEmpty()) {
                    NewDrawingChoice choice;
                    choice.model = view->base()->filePath();
                    createDrawing(choice);
                    break;
                }
            }
        }
        if (++state->step > steps) {
            timer->stop();
            // Every document closed: what memory they leave behind shows how much of the growth over
            // the run was theirs (their history included) and how much is lost.
            const double before = process::memoryUse().privateMB;
            const int open = m_documents->count();
            finishCommand(false, true);
            for (int i = open - 1; i >= 0; --i) {
                if (auto* view = qobject_cast<DocumentView*>(m_documents->widget(i))) {
                    removeDocument(view);
                }
            }
            QTimer::singleShot(3000, this, [state, steps, before, open] {
                spdlog::info("monkey: {} documents closed: {:.0f} MB private before, {:.0f} MB after", open, before,
                             process::memoryUse().privateMB);
                spdlog::info("monkey: {} steps, no crash", steps);
                state->done = true;
                spdlog::default_logger()->flush();
                QApplication::exit(0);
            });
            return;
        }
        if (state->step % 100 == 0) { // a long run shows here whether memory keeps growing
            const process::MemoryUse use = process::memoryUse();
            spdlog::info("monkey: memory at step {} with {} documents: {:.0f} MB working set, {:.0f} MB private",
                         state->step, m_documents->count(), use.workingSetMB, use.privateMB);
        }
        std::mt19937& random = state->random;
        const auto pick = [&random](int n) { return n <= 0 ? 0 : static_cast<int>(random() % static_cast<unsigned>(n)); };
        QWidget* graphics = graphicsOf(m_activeView);
        const auto somewhere = [&] {
            return QPoint(pick(std::max(1, graphics->width())), pick(std::max(1, graphics->height())));
        };
        // A sketch starts only on a plane picked on screen, which random clicks rarely do: now and then one
        // starts on a default plane. While sketching, most steps that would end the sketch click instead, so
        // its tools get a few points.
        const bool sketching = sketchEditor() != nullptr;
        if (!sketching && !m_command && activeDocument() && m_activeView->viewer() && pick(25) == 0) {
            const int plane = pick(3);
            note("sketch on plane " + std::to_string(plane));
            startSketchOn(referencePlane(plane), referencePlaneName(plane));
            return;
        }
        int what = pick(100);
        if (sketching && what >= 67 && what < 84 && pick(3) != 0) {
            what = 40; // a click
        }
        if (what < 40) {
            // While sketching, mostly the sketch tools: any other command would end the sketch at once.
            const bool sketchTools = sketching && pick(3) != 0;
            QStringList enabled;
            for (const QString& id : m_registry->ids()) {
                const QAction* action = m_registry->action(id);
                if (action && action->isEnabled() && !leavesTheTest(id) &&
                    (!sketchTools || id.startsWith(QLatin1String("sketch.")))) {
                    enabled << id;
                }
            }
            if (!enabled.isEmpty()) {
                const QString id = enabled[pick(static_cast<int>(enabled.size()))];
                note("command " + id.toStdString());
                m_registry->trigger(id);
            }
        } else if (what < 58 && graphics) {
            const QPoint at = somewhere();
            const Qt::KeyboardModifiers keys = pick(4) == 0 ? Qt::ControlModifier : Qt::NoModifier;
            note("click at " + std::to_string(at.x()) + "," + std::to_string(at.y()));
            mouse(graphics, QEvent::MouseMove, at, Qt::NoButton, keys);
            mouse(graphics, QEvent::MouseButtonPress, at, Qt::LeftButton, keys);
            mouse(graphics, QEvent::MouseButtonRelease, at, Qt::LeftButton, keys);
        } else if (what < 64 && graphics) {
            const QPoint from = somewhere();
            const QPoint to = somewhere();
            const Qt::MouseButton button = pick(3) == 0 ? Qt::MiddleButton : Qt::LeftButton;
            note("drag from " + std::to_string(from.x()) + "," + std::to_string(from.y()));
            mouse(graphics, QEvent::MouseButtonPress, from, button, Qt::NoModifier);
            for (int k = 1; k <= 4; ++k) {
                mouse(graphics, QEvent::MouseMove, from + (to - from) * k / 4, button, Qt::NoModifier);
            }
            mouse(graphics, QEvent::MouseButtonRelease, to, button, Qt::NoModifier);
        } else if (what < 67 && graphics) {
            const QPoint at = somewhere();
            note("double click");
            mouse(graphics, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::NoModifier);
            mouse(graphics, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoModifier);
            mouse(graphics, QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::NoModifier);
            mouse(graphics, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoModifier);
        } else if (what < 76) {
            note("accept the command");
            finishCommand(true);
        } else if (what < 84) {
            note("cancel the command");
            finishCommand(false, pick(4) == 0);
        } else if (what < 90 && m_documents->count() > 0) {
            const int tab = pick(m_documents->count());
            note("tab " + std::to_string(tab));
            m_documents->setCurrentIndex(tab);
        } else if (what < 96 && graphics) {
            static const int kKeys[] = {Qt::Key_Escape, Qt::Key_Return, Qt::Key_Delete, Qt::Key_Space, Qt::Key_Tab,
                                        Qt::Key_Left,   Qt::Key_Up,     Qt::Key_L,      Qt::Key_C,     Qt::Key_D};
            const int code = kKeys[pick(static_cast<int>(std::size(kKeys)))];
            note("key " + std::to_string(code));
            key(graphics, code);
        } else {
            const QString id = pick(2) == 0 ? QStringLiteral("edit.undo") : QStringLiteral("edit.redo");
            note("command " + id.toStdString());
            m_registry->trigger(id);
        }
    });
    // After the files given have opened (MainWindow::ready), or at once when there are none.
    QTimer::singleShot(3000, timer, [timer] { timer->start(); });
}

} // namespace bl::ui
