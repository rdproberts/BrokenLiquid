// What the main window does for the tracks and vias of a layout.

#include "board/HandRoute.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/RouteTools.h"

#include <QMenu>

#include <algorithm>

namespace bl::ui {
namespace {

bool hasTracks(const LayoutView* view) { // or vias, among what is selected
    if (!view || !view->document()) return false;
    const board::Layout& layout = view->document()->design().layout;
    return std::ranges::any_of(view->selected(), [&](const QUuid& id) { return layout.tracks.contains(id) || layout.vias.contains(id); });
}

} // namespace

void MainWindow::registerRouting() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, const QString& tip,
                                std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.scope = KeyScope::Graphics;
        s.tooltip = tip;
        m_boardCommands << s.id;
        m_registry->add(s, std::move(fn));
    };
    command("board.track", tr("Route Track"), "board-track", QKeySequence(Qt::Key_X),
            tr("Draw a track from a pad, a via or a track. It stops where a rule would be broken"), [this] {
                if (activeLayout()) startCommand(std::make_unique<TrackCommand>(*this));
            });
    command("board.track.drag", tr("Drag Tracks"), "board-track-drag", QKeySequence(Qt::Key_G),
            tr("Drag tracks, corners and vias. What they are joined to follows"), [this] {
                if (activeLayout()) startCommand(std::make_unique<DragCopperCommand>(*this));
            });
    command("board.track.trim", tr("Delete to Branch"), "trim", {},
            tr("Delete the selected tracks as far as the next branch or pad on both sides"), [this] { deleteTracks(false); });
    command("board.track.remove", tr("Delete Whole Track"), "delete", {},
            tr("Delete the selected tracks from pad to pad, with their vias and branches"), [this] { deleteTracks(true); });
}

void MainWindow::updateRouteCommands() {
    const LayoutView* view = activeLayout();
    const auto action = [this](const char* id) { return m_registry->action(QString::fromLatin1(id)); };
    const bool idle = view && view->document() && !m_command, some = idle && hasTracks(view);
    action("board.track")->setEnabled(idle);
    action("board.track.drag")->setEnabled(idle);
    action("board.track.trim")->setEnabled(some);
    action("board.track.remove")->setEnabled(some);
}

void MainWindow::addRoutingTo(QMenu& menu) {
    menu.addAction(m_registry->action(QStringLiteral("board.track")));
    menu.addAction(m_registry->action(QStringLiteral("board.track.drag")));
    if (hasTracks(activeLayout())) {
        menu.addAction(m_registry->action(QStringLiteral("board.track.trim")));
        menu.addAction(m_registry->action(QStringLiteral("board.track.remove")));
    }
    menu.addSeparator();
}

void MainWindow::deleteTracks(bool whole) {
    LayoutView* view = activeLayout();
    if (!hasTracks(view) || m_command) return;
    board::BoardDocument* document = view->document();
    board::RouteEdit all;
    for (const QUuid& id : view->selected()) {
        const board::RouteEdit edit = board::deleteRun(document->design(), id, whole);
        if (!edit.problem.isEmpty()) {
            showStatus(edit.problem, 6000);
            return;
        }
        all.remove.unite(edit.remove);
    }
    document->transact(tr("Delete Tracks"), [&](board::Design& design) {
        all.apply(design);
        return true;
    });
}

} // namespace bl::ui
