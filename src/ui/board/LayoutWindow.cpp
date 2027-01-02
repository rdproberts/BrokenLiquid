// What the main window does for the layout of a board.

#include "board/BoardDocument.h"
#include "ui/CommandBar.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/FootprintDialog.h"
#include "ui/board/LayoutTools.h"
#include "ui/board/LibraryDialog.h"
#include "ui/board/MarkTools.h"
#include "ui/board/SchematicView.h"

#include <QMenu>

namespace bl::ui {

LayoutView* MainWindow::activeLayout() {
    BoardPage* page = m_activeView ? m_activeView->board() : nullptr;
    return page && page->showsLayout() ? page->layout() : nullptr;
}

void MainWindow::registerLayout() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, const QString& tip,
                                std::function<void()> fn, bool checkable = false) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.scope = KeyScope::Graphics;
        s.tooltip = tip;
        s.checkable = checkable;
        m_boardCommands << s.id;
        return m_registry->add(s, std::move(fn));
    };
    const auto look = [this](std::function<void(board::Look&)> change) {
        return [this, change = std::move(change)] {
            if (LayoutView* view = activeLayout()) {
                view->changeLook(change);
            }
        };
    };
    using board::Look;
    using board::LayoutPreset;
    command("board.libraryReview", tr("Library Review"), "library-review", {},
            tr("Check components and review changes from their libraries"),
            [this] { showLibraryReview(this, activeBoard()); });
    command("board.footprint", tr("Footprint Editor"), "footprint", {}, tr("Draw and check pads and package outlines"),
            [this] { showFootprintEditor(this, activeBoard()); });
    command("board.layout", tr("Layout"), "board-layout", QKeySequence(Qt::Key_B), tr("Go from the circuit to the layout of the board, and back"),
            [this] {
                if (BoardPage* page = m_activeView ? m_activeView->board() : nullptr) {
                    page->showLayout(!page->showsLayout());
                }
            },
            true);
    command("board.layer.next", tr("Next Copper Layer"), "layer-next", QKeySequence(Qt::Key_PageDown), tr("Work on the next layer of copper. The others fade"),
            look([](Look& l) { board::goThrough(l, 1); }));
    command("board.layer.previous", tr("Previous Copper Layer"), "layer-previous", QKeySequence(Qt::Key_PageUp),
            tr("Work on the layer of copper before this one. The others fade"), look([](Look& l) { board::goThrough(l, -1); }));
    command("board.layers.all", tr("All Layers"), "layers-all", QKeySequence(Qt::Key_1), tr("Show all layers people work on"),
            look([](Look& l) { board::show(LayoutPreset::All, l); }));
    command("board.layers.top", tr("Board from Above"), "layers-top", QKeySequence(Qt::Key_2), tr("Show the board as it is seen from above"),
            look([](Look& l) { board::show(LayoutPreset::Top, l); }));
    command("board.layers.bottom", tr("Board Turned Over"), "layers-bottom", QKeySequence(Qt::Key_3), tr("Show the board as it is seen from below"),
            look([](Look& l) { board::show(LayoutPreset::Bottom, l); }));
    command("board.layers.copper", tr("Only Copper"), "layers-copper", QKeySequence(Qt::Key_4), tr("Show only the layers of copper"),
            look([](Look& l) { board::show(LayoutPreset::Copper, l); }));
    command("board.below", tr("See from Below"), "view-bottom", QKeySequence(Qt::Key_V), tr("See the same layers from the other side of the board"),
            look([](Look& l) { l.fromBelow = !l.fromBelow; }), true);
    for (const auto& [id, label, icon, tip, kind] : {
             std::tuple("board.text", tr("Text on Board"), "board-text", tr("Put a text on silkscreen, copper or mask, or cut it out of a copper area"), MarkCommand::Kind::Text),
             {"board.logo", tr("Logo"), "board-logo", tr("Put a logo from a drawing or a picture on the board"), MarkCommand::Kind::Logo},
             {"board.marks", tr("Marks for Making"), "board-marks", tr("Put alignment marks, tooling holes, dimensions and tables on the board"), MarkCommand::Kind::Making}}) {
        command(id, label, icon, {}, tip, [this, kind = kind] { if (activeLayout()) startCommand(std::make_unique<MarkCommand>(*this, kind)); });
    }
    command("board.labels", tr("Arrange Labels"), "board-labels", {}, tr("Put the names and values of all or the selected parts in order, off pads and each other"),
            [this] { if (activeLayout()) startCommand(std::make_unique<LabelsCommand>(*this)); });
    command("board.measure", tr("Measure on Board"), "measure", QKeySequence(Qt::Key_M), tr("Measure between two places on the board"),
            [this] { startLayoutTool(true); });
    command("board.origin", tr("Place Origin"), "board-origin", QKeySequence(), tr("Choose where the coordinates and the grid of the board begin"),
            [this] { startLayoutTool(false); });
    command("board.units", tr("Millimetres or Mils"), "board-units", QKeySequence(Qt::Key_Q),
            tr("Show lengths on the board in millimetres, or in thousandths of an inch (mil)"), [this] {
                Units u = units();
                u.system = u.system == UnitSystem::Inch ? UnitSystem::Millimetre : UnitSystem::Inch;
                setDocumentUnits(u);
            });
    registerOutline();
    registerRouting();
    registerCopper();
    registerUpdate();
    registerSolid();
}

void MainWindow::startLayoutTool(bool measure) {
    if (activeLayout()) {
        startCommand(std::make_unique<LayoutTool>(*this, measure ? LayoutTool::Task::Measure : LayoutTool::Task::Origin));
    }
}

void MainWindow::updateLayoutCommands() {
    const LayoutView* view = activeLayout();
    const auto action = [this](const char* id) { return m_registry->action(QString::fromLatin1(id)); };
    for (const char* id : {"board.layer.next", "board.layer.previous", "board.layers.all", "board.layers.top", "board.layers.bottom", "board.layers.copper",
                           "board.below", "board.text", "board.logo", "board.marks", "board.labels", "board.measure", "board.origin", "board.units"}) {
        action(id)->setEnabled(view != nullptr);
    }
    const bool sketching = activeBoard() && m_activeView->board()->sketching();
    action("board.layout")->setEnabled(activeBoard() && !sketching);
    action("board.footprint")->setEnabled(activeBoard() && !sketching);
    action("board.libraryReview")->setEnabled(!sketching);
    updateOutlineCommands();
    action("board.layout")->setChecked(view != nullptr);
    action("board.below")->setChecked(view && view->layout().look().fromBelow);
    updateRouteCommands();
    updateCopperCommands();
    updateLayoutState();
    updateSolidCommands();
}

void MainWindow::connectLayout(DocumentView* view) {
    BoardPage* page = view->board();
    LayoutView* layout = page->layout();
    connect(page, &BoardPage::solidRequested, this, [this, view] { showSolid(view); });
    connect(page, &BoardPage::switched, this, [this, view, page] {
        if (view == m_activeView) {
            if (m_command && !m_finishingCommand) { // a sketch that is finished goes back to the layout itself
                finishCommand(m_command->keepOnInterrupt(), true);
            }
            const bool sketching = view->board()->sketching();
            m_commandBar->setTabVisible(m_sketchTab, sketching);
            m_commandBar->setTabVisible(m_solidTab, page->showsSolid());
            m_commandBar->setCurrentTab(sketching ? m_sketchTab : page->showsSolid() ? m_solidTab : activeLayout() ? m_layoutTab : m_boardTab);
            updateDocumentState();
            updateSelectionStatus();
        }
    });
    for (const QString& id : std::as_const(m_boardCommands)) { // and not the keys of the 3D view, which has the arrows
        if (m_registry->spec(id)->scope == KeyScope::Graphics) {
            page->schematic()->addAction(m_registry->action(id));
            layout->addAction(m_registry->action(id));
        }
    }
    connect(layout, &LayoutView::lookChanged, this, &MainWindow::updateLayoutCommands);
    connect(layout, &LayoutView::contentsChanged, this, &MainWindow::updateRouteCommands);
    connect(layout, &LayoutView::contentsChanged, this, &MainWindow::updateCopperCommands);
    connect(layout, &SheetCanvas::deleteRequested, this, &MainWindow::eraseOnBoard);
    connect(layout, &LayoutView::said, this, [this](const QString& text) { showStatus(text); });
    connect(layout, &SheetCanvas::paintsSlowly, this, [this](const QString& text) { showStatus(text, 12000); });
    connect(layout, &SheetCanvas::contextMenuRequested, this, &MainWindow::showLayoutMenu);
    connect(layout, &SheetCanvas::sheetMenuRequested, this, &MainWindow::showBoardTabMenu);
    connect(layout, &SheetCanvas::editRequested, this, [this, layout](const QUuid& id) {
        if (const board::Placement* part = layout->document()->design().layout.placements.find(id)) {
            editOnBoard(part->component);
        } else {
            editForm(id);
        }
    });
}

void MainWindow::layoutSelectionChanged() {
    const LayoutView* view = activeLayout();
    const QSet<QUuid> ids = view->selected();
    if (ids.size() == 1) {
        const board::Layout& layout = view->document()->design().layout;
        const QSet<QUuid> nets = board::netsOf(layout, ids);
        if (const board::Placement* part = layout.placements.find(*ids.begin())) {
            m_boardTree->select(part->component);
        } else if (nets.size() == 1) {
            m_boardTree->select(*nets.begin());
        }
    }
}

void MainWindow::showLayoutMenu(const QPoint& global) {
    const LayoutView* view = activeLayout();
    if (!view) {
        return;
    }
    QMenu menu(this);
    const auto add = [&](std::initializer_list<const char*> ids) {
        for (const char* id : ids) {
            menu.addAction(m_registry->action(QString::fromLatin1(id)));
        }
        menu.addSeparator();
    };
    if (view->selection().size() == 1 && view->layout().layout().kindOf(view->selection().front()) == board::LayoutKind::Part) {
        add({"board.edit"});
    }
    addGoTo(menu);
    addOutlineMenu(menu);
    addRoutingTo(menu);
    addCopperTo(menu);
    if (m_registry->action(QStringLiteral("board.delete"))->isEnabled()) {
        add({"board.delete"});
    }
    add({"view.fit", "view.zoomArea"});
    add({"board.layers.all", "board.layers.top", "board.layers.bottom", "board.layers.copper", "board.below"});
    add({"board.text", "board.logo", "board.marks", "board.labels"});
    add({"board.measure", "board.origin", "board.units"});
    menu.exec(global);
}

} // namespace bl::ui
