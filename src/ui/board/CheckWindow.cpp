// The electrical check in the main window, and its picture: --smoke-demo schematic-check, a circuit with mistakes in it and the list
// beside its page. -ignored: some are ignored and shown. -rules, -pins: the dialog with the weights, and with the pins that may meet.

#include "bench/CheckFixture.h"
#include "board/BoardDocument.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/CircuitPanel.h"
#include "ui/board/SchematicView.h"

#include <QAction>
#include <QCheckBox>
#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {

void MainWindow::registerCircuitCheck() {
    CommandSpec s;
    s.id = QStringLiteral("board.check");
    s.label = tr("Check Circuit");
    s.icon = QStringLiteral("circuit-check");
    s.tooltip = tr("List what is joined or open and should not be, beside the page. The list follows every change");
    s.checkable = true;
    m_boardCommands << s.id;
    m_registry->add(s, [this] {
        if (BoardPage* page = m_activeView ? m_activeView->board() : nullptr) {
            const bool on = m_registry->action(QStringLiteral("board.check"))->isChecked();
            if (on) {
                page->showLayout(false);
            }
            page->circuitPanel()->setVisible(on);
            page->schematic()->setFocus();
        }
    });
}

void MainWindow::connectCircuitCheck(DocumentView* view) {
    BoardPage* page = view->board();
    connect(page->circuitPanel(), &CircuitPanel::picked, page, [this, page](const QUuid& at, const QUuid& item) {
        if (!m_command) {
            page->showPage(at);
            page->schematic()->revealItem(item);
        }
    });
    connect(page->circuitPanel(), &CircuitPanel::closed, this, [this, page] {
        page->circuitPanel()->hide();
        updateBoardCommands();
        page->schematic()->setFocus();
    });
}

void MainWindow::updateCircuitCheck() {
    const BoardPage* page = activeBoard() ? m_activeView->board() : nullptr;
    QAction* action = m_registry->action(QStringLiteral("board.check"));
    action->setEnabled(page != nullptr);
    action->setChecked(page && !page->showsLayout() && !page->inner() && !page->circuitPanel()->isHidden());
}

void MainWindow::runCheckDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    const bench::CheckedCircuit right(2);
    d->transact(QStringLiteral("Circuit"), [&](board::Design& design) {
        const QUuid file = design.fileId;
        design = right.design;
        design.fileId = file;
        QRandomGenerator random(4);
        for (const bench::Mistake& mistake : bench::mistakes()) {
            if (mistake.fault != board::CircuitFault::NoSymbol && mistake.fault != board::CircuitFault::Reference) {
                mistake.make(design, random);
            }
        }
        return true;
    });
    BoardPage* page = m_activeView->board();
    page->showPage(d->circuit().pages.at(1).id);
    page->schematic()->fit();
    m_registry->action(QStringLiteral("board.check"))->trigger();
    CircuitPanel* panel = page->circuitPanel();
    panel->select(board::CircuitFault::PinsClash);
    spdlog::info("demo {}: {} ({} in all)", demo.toStdString(), board::summaryOf(d->circuitFindings()).toStdString(), d->circuitFindings().size());
    if (demo.endsWith(QLatin1String("-ignored"))) {
        d->transact(QStringLiteral("Ignore"), [&](board::Design& design) {
            for (const board::CircuitFinding& f : QList<board::CircuitFinding>(d->circuitFindings())) {
                if (f.fault == board::CircuitFault::PinsClash) {
                    board::ignoreFinding(design, f.key, tr("Only one of them is fitted"));
                }
            }
            return true;
        });
        for (QCheckBox* box : panel->findChildren<QCheckBox*>()) {
            box->setChecked(true);
        }
    } else if (demo.endsWith(QLatin1String("-rules")) || demo.endsWith(QLatin1String("-pins"))) {
        QTimer::singleShot(0, this, [this, pins = demo.endsWith(QLatin1String("-pins"))] {
            board::CircuitRules rules;
            editCircuitRules(this, rules, pins);
        });
    }
}

} // namespace bl::ui
