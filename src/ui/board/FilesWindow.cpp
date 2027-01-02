// The check of files for a factory in the main window, and its picture: --smoke-demo layout-files, a board and files of it in which
// some things have been changed. -right: the same without a change. -time: how long it takes with 500 parts on four layers.

#include "bench/FactoryBoard.h"
#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/FactoryFiles.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/FilesPanel.h"
#include "ui/board/LayoutView.h"

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <spdlog/spdlog.h>

namespace bl::ui {

void MainWindow::registerFileCheck() {
    CommandSpec s;
    s.id = QStringLiteral("board.files.check");
    s.label = tr("Check Factory Files…");
    s.icon = QStringLiteral("factory-check");
    s.tooltip = tr("Compare Gerber, drill, placement and parts list files with this board, and list what is different");
    m_boardCommands << s.id;
    m_registry->add(s, [this] { checkBoardFiles(chooseBoardFiles(this)); });
}

void MainWindow::checkBoardFiles(const QStringList& paths) {
    BoardPage* page = activeBoard() ? m_activeView->board() : nullptr;
    if (page && !paths.isEmpty()) {
        finishCommand(false);
        page->showLayout(true);
        page->filesPanel()->show();
        page->filesPanel()->check(paths);
    }
}

void MainWindow::connectFileCheck(DocumentView* view) {
    FilesPanel* panel = view->board()->filesPanel();
    connect(panel, &FilesPanel::otherWanted, this, [this] { checkBoardFiles(chooseBoardFiles(this)); });
    connect(panel, &FindingsPanel::closed, panel, [page = view->board(), panel] {
        panel->forget();
        panel->hide();
        page->layout()->setFocus();
    });
}

void MainWindow::runFilesDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    const bool large = demo.endsWith(QLatin1String("-time"));
    d->transact(tr("Example"), [&](board::Design& design) {
        design = large ? bench::factoryBoard() : bench::factoryBoard(24, 160);
        return true;
    });
    d->copper().fill();
    static QTemporaryDir folder;
    QElapsedTimer clock;
    clock.start();
    try {
        const QStringList paths = board::writeFactoryFiles(*d, folder.path(), {.board = QStringLiteral("Sensor")});
        spdlog::info("demo {}: {} files written and read back in {} ms", demo.toStdString(), paths.size(), clock.elapsed());
        if (!demo.endsWith(QLatin1String("-right")) && !large) {
            bench::spoilFactoryFiles(folder.path());
        }
    } catch (const std::exception& e) {
        spdlog::error("demo {}: {}", demo.toStdString(), e.what());
        return;
    }
    m_activeView->board()->showLayout(true);
    checkBoardFiles({folder.path()});
    FilesPanel* panel = m_activeView->board()->filesPanel();
    clock.restart();
    while (panel->isBusy() && clock.elapsed() < 20'000) {
        QApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    QApplication::processEvents();
    spdlog::info("demo {}: {} after {} ms", demo.toStdString(), board::summaryOf(panel->report()).toStdString(), clock.elapsed());
    for (const board::FileFinding& f : panel->report().findings) {
        spdlog::info("  {}: {}", std::string(board::keyOf(f.fault)), f.text.toStdString());
    }
    panel->choose(int(board::FileFault::Copper));
}

} // namespace bl::ui
