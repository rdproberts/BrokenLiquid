// What the main window does to bring a layout up to date with its circuit, and the line of the status bar about it.

#include "board/BoardDocument.h"
#include "board/LayoutUpdate.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/Icons.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutView.h"
#include "ui/board/UpdateDialog.h"

#include <QStatusBar>
#include <QToolButton>

#include <algorithm>

namespace bl::ui {

void MainWindow::registerUpdate() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QString& tip, std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.scope = KeyScope::Graphics;
        s.tooltip = tip;
        m_boardCommands << s.id;
        m_registry->add(s, std::move(fn));
    };
    command("board.update", tr("Update from Schematic"), "board-update", tr("Bring the layout up to date with the circuit, after a look at what is different"),
            [this] { updateFromSchematic(); });
    command("board.compare", tr("Compare with Schematic"), "board-compare", tr("List what the circuit and the layout say differently, and change nothing"),
            [this] { updateFromSchematic(true); });

    m_statusLayout = new QToolButton(statusBar());
    m_statusLayout->setObjectName(QStringLiteral("StatusLayout"));
    m_statusLayout->setAutoRaise(true);
    m_statusLayout->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_statusLayout->setIcon(icon(QStringLiteral("board-update")));
    m_statusLayout->hide();
    connect(m_statusLayout, &QToolButton::clicked, this, [this] { updateFromSchematic(); });
    statusBar()->insertPermanentWidget(1, m_statusLayout); // behind what is selected
}

void MainWindow::updateFromSchematic(bool onlyLook) {
    board::BoardDocument* d = activeBoard();
    if (!d || m_activeView->board()->sketching()) {
        return;
    }
    finishCommand(false);
    if (d->comparison().agrees()) {
        showStatus(tr("The layout has the same components and nets as the circuit."));
        return;
    }
    BoardPage* page = m_activeView->board();
    page->showLayout(true);
    LayoutView* view = page->layout();
    view->clearSelection();
    int end = QDialog::Rejected;
    board::LayoutUpdate::Result result;
    {
        UpdateDialog dialog(*d, *view, onlyLook ? UpdateDialog::Mode::Compare : UpdateDialog::Mode::Update, this);
        if (!onlyLook) {
            view->fit(); // new components are beside the board
        }
        const QPoint corner = view->mapToGlobal(view->rect().bottomRight());
        dialog.move(corner - QPoint(dialog.width() + 24, dialog.height() + 56)); // where it hides the least of the board
        end = dialog.exec();
        result = dialog.result();
    }
    if (end == UpdateDialog::kUpdate) {
        updateFromSchematic();
        return;
    }
    if (end != QDialog::Accepted) {
        return;
    }
    std::vector<board::Piece> left = result.unclear;
    left.insert(left.end(), result.notReached.begin(), result.notReached.end());
    const auto count = static_cast<int>(result.done.size());
    const QString done = count == 1 ? tr("1 change made.") : tr("%1 changes made.").arg(count);
    if (left.empty()) {
        view->setSelection({result.placed.begin(), result.placed.end()});
        showStatus(done);
        return;
    }
    QList<QUuid> ids;
    for (const board::Piece& piece : left) {
        ids << piece.id;
    }
    view->setSelection(ids);
    showStatus(tr("%1 The selected copper leads to several nets, to none, or no longer to its pad.").arg(done), 12000);
}

void MainWindow::updateLayoutState() {
    const board::BoardDocument* d = activeBoard();
    for (const char* id : {"board.update", "board.compare"}) {
        m_registry->action(QString::fromLatin1(id))->setEnabled(d && !m_activeView->board()->sketching());
    }
    if (d && d->previewing()) {
        return; // it is worked out once that is over
    }
    qsizetype count = 0;
    bool isStarted = false;
    if (d) {
        const board::Layout& layout = d->design().layout;
        isStarted = !layout.placements.isEmpty() || !layout.tracks.isEmpty() || !layout.vias.isEmpty() || !layout.areas.isEmpty();
        if (isStarted || activeLayout()) { // as long as only a circuit is drawn nobody waits for a board
            count = std::ssize(d->comparison().list);
        }
    }
    m_statusLayout->setVisible(count > 0);
    if (count == 0) {
        return;
    }
    m_statusLayout->setText(!isStarted  ? (count == 1 ? tr("1 component to place") : tr("%1 components to place").arg(count))
                            : count == 1 ? tr("Layout: 1 difference")
                                         : tr("Layout: %1 differences").arg(count));
    QStringList lines;
    for (const board::LayoutDifference& one : d->comparison().list) {
        if (lines.size() == 8) {
            lines << QStringLiteral("…");
            break;
        }
        lines << one.text;
    }
    m_statusLayout->setToolTip(tr("The layout differs from the circuit. Click to bring it up to date.") + QStringLiteral("\n\n") + lines.join(QLatin1Char('\n')));
}

} // namespace bl::ui
