// What the main window does for a board in three dimensions.

#include "board/BoardDocument.h"
#include "board/SolidDocument.h"
#include "board/Taken.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardColorsDialog.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/FinishDialogs.h"
#include "ui/board/LayoutView.h"
#include "ui/board/SolidPage.h"

#include <QMessageBox>

namespace bl::ui {
namespace {

// Those of the 3D view that work on a board as on a part. The others change a part, and this one follows its design.
constexpr const char* kViewCommands[] = {
    "view.fit", "view.zoomArea", "view.previous", "view.section", "view.front", "view.back", "view.left", "view.right", "view.top", "view.bottom",
    "view.isometric", "view.dimetric", "view.trimetric", "view.normalTo", "view.turnLeft", "view.turnRight", "view.turnUp", "view.turnDown",
    "view.turnLeftQuarter", "view.turnRightQuarter", "view.turnUpQuarter", "view.turnDownQuarter", "view.zoomIn", "view.zoomOut", "view.orientation",
    "view.style.shadedEdges", "view.style.shaded", "view.style.hlr", "view.style.hlv", "view.style.wireframe", "evaluate.measure"};

} // namespace

void MainWindow::registerSolid() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, const QString& tip, std::function<void()> fn,
                                bool checkable = false) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.scope = KeyScope::Graphics;
        s.tooltip = tip;
        s.checkable = checkable;
        m_boardCommands << s.id;
        m_registry->add(s, std::move(fn));
    };
    command("board.solid", tr("Board in 3D"), "board-3d", QKeySequence(Qt::SHIFT | Qt::Key_B), tr("See the board with its parts in three dimensions, and go back to the layout"),
            [this] {
                BoardPage* page = m_activeView ? m_activeView->board() : nullptr;
                if (page && page->showsSolid()) {
                    page->showLayout(true);
                } else if (page) {
                    showSolid(m_activeView);
                }
            },
            true);
    command("board.export", tr("Export Board…"), "export", {}, tr("Write a 3D file of the plate and its parts"),
            [this] { exportDocument(true); });
    command("board.fit", tr("3D Check…"), "interference", {}, tr("Check the fit between parts and against a housing"),
            [this] { if (auto* d = activeBoard()) showFitCheck(this, *d); });
    const auto change = [this](bool PrintShown::*what) {
        return [this, what] {
            PrintShown shown = printShown();
            shown.*what = !(shown.*what);
            showPrint(shown);
            for (DocumentView* view : views()) {
                view->refreshPrints();
                if (view->board() && view->board()->solidPage()) {
                    view->board()->solidPage()->view()->refreshPrints();
                }
            }
            updateSolidCommands();
        };
    };
    command("board.solid.copper", tr("Copper in 3D"), "board-3d-copper", {}, tr("Show tracks, pads and copper areas on boards in three dimensions"),
            change(&PrintShown::copper), true);
    command("board.solid.print", tr("Print in 3D"), "board-3d-print", {}, tr("Show the printed names and outlines on boards in three dimensions"),
            change(&PrintShown::print), true);
    command("board.solid.areas", tr("Keep-outs in 3D"), "board-keep-out", {}, tr("Show keep-outs and height limits on boards in three dimensions"),
            change(&PrintShown::areas), true);
    command("board.solid.reveal", tr("Show in Layout"), "board-layout", {}, tr("Go to the layout, with the picked part selected there"), [this] {
        if (BoardPage* page = m_activeView ? m_activeView->board() : nullptr; page && page->showsSolid()) {
            const QUuid component = pickedOnSolid();
            page->showLayout(true);
            if (!component.isNull()) {
                page->reveal(component);
            }
        }
    });
    command("board.colors", tr("Board Colours…"), "board-colors", {}, tr("The colours of the solder mask and of the print"), [this] {
        board::BoardDocument* d = activeBoard();
        if (!d) {
            return;
        }
        BoardColorsDialog dialog(d->design().layout.stack, this);
        if (dialog.exec() == QDialog::Accepted) {
            d->transact(tr("Board Colours"), [&](board::Design& design) {
                design.layout.stack.maskColor = dialog.mask();
                design.layout.stack.printColor = dialog.print();
                return true;
            });
        }
    });
}

void MainWindow::showSolid(DocumentView* view) {
    BoardPage* page = view->board();
    if (m_command) {
        finishCommand(m_command->keepOnInterrupt());
        if (m_command) {
            return; // it wants more input first
        }
    }
    const bool isFirst = !page->solidPage();
    if (isFirst) {
        SolidPage* solid = page->makeSolidPage(*m_registry);
        render::OcctViewer* viewer = solid->view()->viewer();
        connect(viewer, &render::OcctViewer::contextMenuRequested, this, &MainWindow::showViewMenu);
        connect(viewer, &render::OcctViewer::selectionChanged, this, &MainWindow::onViewerSelection);
        connect(viewer, &render::OcctViewer::glFailed, this, [this, page = QPointer(page)](const QString& error) {
            if (page) {
                page->showLayout(true);
            }
            QMessageBox::critical(this, tr("Graphics problem"), tr("The board cannot be shown in 3D: the 3D view did not start.\n\n%1").arg(error));
        }, Qt::SingleShotConnection);
        connect(solid, &SolidPage::tabMenuRequested, this, &MainWindow::showBoardTabMenu);
        m_registry->attachGraphics(viewer);
        for (const char* id : {"board.solid", "board.solid.copper", "board.solid.print", "board.solid.areas"}) {
            viewer->addAction(m_registry->action(QString::fromLatin1(id)));
        }
    }
    page->showSolid();
    applyViewerSettings(view);
    const board::SolidDocument& solid = page->layout()->document()->solid();
    if (const auto& features = solid.model().features; !features.empty() && !features.front().message.isEmpty()) {
        showStatus(features.front().message, 12000);
    } else if (!features.empty() && isFirst && !features.front().board->notes.empty()) {
        showStatus(QString::fromStdString(features.front().board->notes.front()), 12000);
    }
}

void MainWindow::updateSolidCommands() {
    const auto action = [this](const char* id) { return m_registry->action(QString::fromLatin1(id)); };
    BoardPage* page = m_activeView ? m_activeView->board() : nullptr;
    const bool shown = page && page->showsSolid();
    action("board.solid")->setEnabled(page && !page->sketching());
    action("board.solid")->setChecked(shown);
    action("board.solid.reveal")->setEnabled(shown && !pickedOnSolid().isNull());
    action("board.colors")->setEnabled(page && !page->sketching());
    action("board.export")->setEnabled(page && !page->sketching());
    action("board.fit")->setEnabled(page && !page->sketching());
    action("board.solid.copper")->setChecked(printShown().copper);
    action("board.solid.print")->setChecked(printShown().print);
    action("board.solid.areas")->setChecked(printShown().areas);
    if (shown) { // updateDocumentState() has just taken them away, as from any board
        for (const char* id : kViewCommands) {
            action(id)->setEnabled(true);
        }
    }
}

QUuid MainWindow::pickedOnSolid() const { return m_activeView->board()->solidPage()->picked(); }

// The part that is picked is marked in the tree, and named in the status bar.
void MainWindow::solidSelectionChanged() {
    const QUuid id = pickedOnSolid();
    m_registry->action(QStringLiteral("board.solid.reveal"))->setEnabled(!id.isNull());
    const board::Design& design = activeBoard()->design();
    if (board::component(design.circuit, id)) {
        m_boardTree->select(id);
    }
    for (const board::Placement& p : design.layout.placements) {
        if (p.component == id) {
            const board::TakenPart part = board::takenOf(design, p);
            showStatus(part.value.isEmpty() ? part.reference : QStringLiteral("%1   %2").arg(part.reference, part.value));
            break;
        }
    }
}

} // namespace bl::ui
