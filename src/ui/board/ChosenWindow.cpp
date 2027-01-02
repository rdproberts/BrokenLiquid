// What the main window does with the parts, pins and nets that are chosen on a board: going from one view to the same thing in
// another, also from an assembly the board is built into, whether the views follow each other, and finding.

#include "assembly/AssemblyDocument.h"
#include "board/BoardDocument.h"
#include "board/Mounted.h"
#include "render/OcctViewer.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/Icons.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/ChoiceLink.h"
#include "ui/board/LayoutView.h"
#include "ui/board/SolidPage.h"

#include <QDir>
#include <QFileInfo>
#include <QMenu>

namespace bl::ui {
namespace {

constexpr const char* kPlaces[] = {"board.goto.circuit", "board.goto.layout", "board.goto.solid", "board.goto.list"};

} // namespace

void MainWindow::registerChosen() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, const QString& tip, std::function<void()> fn,
                                bool checkable = false) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.tooltip = tip;
        s.checkable = checkable;
        m_boardCommands << s.id;
        m_registry->add(s, std::move(fn));
    };
    command("board.find", tr("Find on Board"), "board-find", QKeySequence::Find, tr("Find a part, a value, a net or a pin in the circuit, the layout or the board in 3D"), [this] {
        if (BoardPage* page = m_activeView ? m_activeView->board() : nullptr) {
            page->startFinding();
        }
    });
    command("board.goto.circuit", tr("Circuit"), "tree-board", {}, tr("Show what is chosen on the page of the circuit that has it"), [this] { goToChosen(BoardPlace::Circuit); });
    command("board.goto.layout", tr("Layout"), "board-layout", {}, tr("Show what is chosen in the layout"), [this] { goToChosen(BoardPlace::Layout); });
    command("board.goto.solid", tr("Board in 3D"), "board-3d", {}, tr("Show what is chosen on the board in three dimensions"), [this] { goToChosen(BoardPlace::Solid); });
    command("board.goto.list", tr("Parts List"), "parts-list", {}, tr("Open the parts list at the parts that are chosen"), [this] { goToChosen(BoardPlace::List); });
    command("board.follow", tr("Light Up Elsewhere"), "board-follow", {}, tr("What is chosen in the circuit, the layout or in 3D lights up in the other two"),
            [this] {
                setFollowing(following() == Following::Off ? Following::Light : Following::Off);
                updateChosenCommands();
            },
            true);
    command("board.follow.bring", tr("Bring into View"), "board-bring", {}, tr("The other views also turn to what is chosen: to its page, and to its place"),
            [this] {
                setFollowing(following() == Following::Bring ? Following::Light : Following::Bring);
                updateChosenCommands();
            },
            true);
}

void MainWindow::updateChosenCommands() {
    const auto action = [this](const char* id) { return m_registry->action(QString::fromLatin1(id)); };
    const BoardPage* page = m_activeView ? m_activeView->board() : nullptr;
    const bool looking = page && !page->sketching();
    const bool some = looking && !m_command && !activeBoard()->choice().chosen().isEmpty();
    const bool built = !page && mountedPick().has_value();
    action("board.find")->setEnabled(looking);
    action("board.follow")->setEnabled(looking);
    action("board.follow.bring")->setEnabled(looking);
    action("board.follow")->setChecked(following() != Following::Off);
    action("board.follow.bring")->setChecked(following() == Following::Bring);
    action("board.goto.circuit")->setEnabled(built || (some && (page->showsLayout() || page->showsSolid())));
    action("board.goto.layout")->setEnabled(built || (some && !page->showsLayout()));
    action("board.goto.solid")->setEnabled(built || (some && !page->showsSolid()));
    action("board.goto.list")->setEnabled(built || (some && !activeBoard()->choice().chosen().parts.isEmpty()));
}

void MainWindow::addGoTo(QMenu& menu) {
    updateChosenCommands();
    QMenu* places = nullptr;
    for (const char* id : kPlaces) {
        if (QAction* action = m_registry->action(QString::fromLatin1(id)); action->isEnabled()) {
            if (!places) {
                places = menu.addMenu(tr("Go to"));
            }
            places->addAction(action);
        }
    }
    if (places) {
        menu.addSeparator();
    }
}

std::optional<board::MountedPart> MainWindow::mountedPick() const {
    const render::OcctViewer* viewer = m_activeView && !m_activeView->board() && !m_command ? m_activeView->viewer() : nullptr;
    if (!viewer) {
        return std::nullopt;
    }
    const auto picks = viewer->selection();
    if (picks.size() != 1 || picks.front().local.IsNull()) {
        return std::nullopt;
    }
    if (const auto* assembly = m_activeView->assembly()) {
        return board::mountedPart(assembly->model(), m_activeView->bodyOf(picks.front().object), picks.front().local);
    }
    const auto* part = m_activeView->document();
    return part ? board::mountedPart(part->model(), picks.front().local) : std::nullopt;
}

void MainWindow::followMounted() {
    const auto picked = mountedPick();
    const DocumentView* view = picked ? viewOfFile(picked->file) : nullptr;
    if (view && view->board()) {
        view->board()->layout()->document()->choice().set({.parts = {picked->part}}, m_activeView);
    }
    updateChosenCommands();
}

void MainWindow::goToChosen(BoardPlace place) {
    board::Chosen chosen;
    if (const auto picked = mountedPick()) {
        if (!QFileInfo::exists(picked->file)) {
            showStatus(tr("The file of this board is gone: %1").arg(QDir::toNativeSeparators(picked->file)), 12000);
            return;
        }
        openFile(picked->file);
        if (!activeBoard()) {
            return; // it has said why
        }
        chosen.parts = {picked->part};
    } else if (activeBoard()) {
        chosen = activeBoard()->choice().chosen();
    }
    BoardPage* page = m_activeView ? m_activeView->board() : nullptr;
    if (!page || chosen.isEmpty()) {
        return;
    }
    const board::Design& design = activeBoard()->design();
    const auto missing = [&](const QString& where) {
        const QStringList waiting = board::notPlaced(design, chosen);
        showStatus(waiting.isEmpty() ? where.arg(board::nameOf(design, chosen))
                                     : tr("%1: not on the board yet. Update Layout puts new parts there.").arg(waiting.join(QStringLiteral(", "))), 12000);
    };
    switch (place) {
    case BoardPlace::Circuit:
        page->showLayout(false);
        if (!page->bringUp(chosen)) {
            showStatus(tr("%1 is not in the circuit any more.").arg(board::nameOf(design, chosen)), 12000);
        }
        break;
    case BoardPlace::Layout:
        page->showLayout(true);
        if (!page->bringUp(chosen)) {
            missing(tr("%1 has no copper on the board yet."));
        }
        break;
    case BoardPlace::Solid:
        showSolid(m_activeView);
        if (page->showsSolid() && !page->bringUp(chosen)) {
            missing(tr("Nothing of %1 is to be seen on the board in 3D."));
        }
        break;
    case BoardPlace::List: {
        QSet<QUuid> components;
        for (const board::PinRef& part : chosen.parts) {
            components.insert(part.component);
        }
        for (const board::PinRef& pin : chosen.pins) {
            components.insert(pin.component);
        }
        showPartsList(components);
        break;
    }
    }
}

// A net that is chosen is marked in the tree, like a part.
void MainWindow::showChosenInTree() {
    const board::Chosen& chosen = activeBoard()->choice().chosen();
    if (chosen.parts.size() == 1) {
        m_boardTree->select(chosen.parts.begin()->component);
    } else if (chosen.parts.isEmpty() && chosen.nets.size() == 1) {
        m_boardTree->select(*chosen.nets.begin());
    }
}

} // namespace bl::ui
