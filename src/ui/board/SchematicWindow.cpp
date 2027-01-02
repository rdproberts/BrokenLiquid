// What the main window does for the pages of a circuit.

#include "board/BoardDocument.h"
#include "board/Chosen.h"
#include "board/CircuitCopy.h"
#include "board/DesignFile.h"
#include "board/Numbering.h"
#include "board/PageEdit.h"
#include "core/Settings.h"
#include "electrical/PageSheet.h"
#include "ui/CommandBar.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/DrawingDialogs.h"
#include "ui/Icons.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/ComponentDialog.h"
#include "ui/board/ImportParts.h"
#include "ui/board/LayoutView.h"
#include "ui/board/NetCommands.h"
#include "ui/board/PlaceCommand.h"
#include "ui/board/WireCommand.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>

#include <algorithm>

namespace bl::ui {

using board::Design;
using electrical::Pose;

namespace {

const QString kCircuitOnClipboard = QStringLiteral("application/x-brokenliquid-circuit");
constexpr const char* kSelectionCommands[] = {"board.copy", "board.cut", "board.delete"};

} // namespace

void MainWindow::registerSchematic() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, const QString& tip,
                                std::function<void()> fn, bool checkable = false) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.tooltip = tip;
        s.checkable = checkable;
        m_boardCommands << s.id;
        return m_registry->add(s, std::move(fn));
    };
    command("board.importParts", tr("Import Components…"), "open", {}, tr("Check symbols and footprints before adding them to your library"),
            [this] { importParts(this); });
    command("board.place", tr("Place Component"), "place-component", QKeySequence(Qt::Key_P),
            tr("Find a component and put it on this page"), [this] { placeComponent(); });
    command("board.edit", tr("Edit Component"), "edit-component", QKeySequence(), tr("Change the reference, value and footprint of the selected component"),
            [this] {
                const QUuid id = m_activeView->canvas()->selection().value(0);
                const board::Placement* part = activeBoard()->design().layout.placements.find(id);
                editOnBoard(part ? part->component : id);
            });
    command("board.turn", tr("Turn"), "turn-component", QKeySequence(Qt::Key_R), tr("Turn what is selected, or being placed, by 90° anticlockwise"),
            [this] { turnOnBoard(false); });
    command("board.mirror", tr("Mirror"), "mirror", QKeySequence(Qt::Key_X), tr("Mirror what is selected, or being placed, left to right"),
            [this] { turnOnBoard(true); });
    command("board.copy", tr("Copy"), "copy", QKeySequence::Copy, tr("Copy what is selected"), [this] { copyFromBoard(false); });
    command("board.cut", tr("Cut"), "cut", QKeySequence::Cut, tr("Copy what is selected and take it away"), [this] { copyFromBoard(true); });
    command("board.paste", tr("Paste"), "paste", QKeySequence::Paste, tr("Put down what was copied. Components get the next free references"),
            [this] { pasteOnBoard(); });
    command("board.delete", tr("Delete"), "delete", QKeySequence(), tr("Take away what is selected"), [this] { eraseOnBoard(); });
    command("board.selectAll", tr("Select All"), "select-all", QKeySequence::SelectAll, tr("Select everything on this page, or on the layers that are shown"), [this] {
        if (LayoutView* layout = activeLayout()) {
            layout->selectAll();
            return;
        }
        SchematicView* view = m_activeView->board()->schematic();
        const QSet<QUuid> all = electrical::idsOn(view->document()->circuit().pages.at(board::pageAt(view->document()->circuit(), view->page())));
        view->setSelection({all.begin(), all.end()});
    });
    command("board.page.add", tr("New Page"), "board-page-add", QKeySequence(), tr("Add a page to this circuit"), [this] { addBoardPage(); });
    command("board.page.properties", tr("Page Properties"), "sheet-properties", QKeySequence(), tr("The name, size and border of this page"),
            [this] { editBoardPage(); });
    command("board.titleBlock", tr("Title Block"), "title-block", QKeySequence(), tr("Fill in the title block, the same on all pages"),
            [this] { editBoardTitle(); });
    command("board.ansi", tr("American Symbols"), "symbols-ansi", QKeySequence(),
            tr("Draw all symbols the American way (ANSI), or the international one (IEC) when this is off"),
            [this] {
                const bool on = m_registry->action(QStringLiteral("board.ansi"))->isChecked();
                activeBoard()->transact(on ? tr("American Symbols") : tr("International Symbols"), [on](Design& design) {
                    design.drafting.symbols = on ? electrical::SymbolStyle::Ansi : electrical::SymbolStyle::Iec;
                    return true;
                });
            },
            true);
    command("board.wire", tr("Wire"), "schematic-wire", QKeySequence(Qt::Key_W), tr("Connect pins on this page"),
            [this] { startCommand(std::make_unique<WireCommand>(*this)); });
    const auto changeWire = [this](bool split) {
        const auto* view = m_activeView->board()->schematic();
        const auto ids = view->selected();
        const bool changed = activeBoard()->transact(split ? tr("Split Wire") : tr("Join Wires"), [&](Design& design) {
            auto& page = design.circuit.pages[board::pageAt(design.circuit, view->page())];
            if (!split) return electrical::joinWires(page, ids);
            for (const QUuid& id : ids)
                if (const auto at = electrical::middleOfWire(page, id)) return electrical::splitWireAt(page, id, *at);
            return false;
        });
        if (!changed) showStatus(split ? tr("Select a wire that is long enough to split.") : tr("Select two straight pieces with no branch between them."));
    };
    command("board.splitWire", tr("Split Wire"), "split-body", {}, tr("Split the selected wire at its middle"), [=] { changeWire(true); });
    command("board.joinWires", tr("Join Wires"), "schematic-wire", {}, tr("Join two pieces into one straight wire"), [=] { changeWire(false); });
    registerParts();
    registerNets();
    registerCircuitCheck();
    registerChosen();
    registerFileCheck();
    registerLayout();
}

void MainWindow::updateBoardCommands() {
    const board::BoardDocument* d = activeBoard();
    const SchematicView* view = d && !activeLayout() && !m_activeView->board()->inner() ? m_activeView->board()->schematic() : nullptr; // null: no page is shown
    const auto* naming = dynamic_cast<const NameCommand*>(m_command.get());
    const bool placing = dynamic_cast<const PlaceCommand*>(m_command.get()) || (naming && naming->turns());
    const bool some = view && !m_command && !view->selection().isEmpty();
    const auto enable = [this](const char* id, bool on) { m_registry->action(QString::fromLatin1(id))->setEnabled(on); };
    for (const char* id : {"board.page.add", "board.selectAll"}) {
        enable(id, d != nullptr);
    }
    QAction* print = m_registry->action(QStringLiteral("file.print"));
    print->setEnabled(d || activeDrawing());
    const QString ofDrawing = tr("Print the drawing at its true scale"), ofCircuit = tr("Print pages of the circuit, with a preview");
    print->setToolTip(print->toolTip().replace(d ? ofDrawing : ofCircuit, d ? ofCircuit : ofDrawing)); // the key stays behind it
    print->setStatusTip(d ? ofCircuit : ofDrawing);
    for (const char* id : {"board.place", "board.paste", "board.page.properties", "board.titleBlock", "board.ansi"}) {
        enable(id, view != nullptr);
    }
    for (const char* id : kSelectionCommands) {
        enable(id, some);
    }
    enable("board.wire", view && !m_command);
    enable("board.splitWire", some && view->selection().size() == 1);
    enable("board.joinWires", some && view->selection().size() == 2);
    enable("board.turn", some || placing);
    enable("board.mirror", some || placing);
    const LayoutView* layout = activeLayout();
    const QUuid one = layout && layout->selection().size() == 1 ? layout->selection().front() : QUuid();
    enable("board.edit", (some && view->selection().size() == 1) || (!m_command && layout && d->design().layout.placements.contains(one)));
    updatePartsCommands();
    updateLayoutCommands();
    updateNetCommands();
    updateCircuitCheck();
    updateChosenCommands();
    // Only somebody who has turned the preview on, or has a board, finds them.
    const bool offered = d || m_registry->action(QStringLiteral("file.new.board"))->isVisible();
    for (const QString& id : std::as_const(m_boardCommands)) {
        m_registry->action(id)->setVisible(offered);
    }
    if (d) {
        m_registry->action(QStringLiteral("board.ansi"))->setChecked(d->design().drafting.symbols == electrical::SymbolStyle::Ansi);
    }
}

void MainWindow::connectBoard(DocumentView* view) {
    SchematicView* schematic = view->board()->schematic();
    connect(schematic, &SheetCanvas::editRequested, this, &MainWindow::editOnBoard);
    connect(schematic, &SheetCanvas::sheetEditRequested, this, &MainWindow::editBoardTitle);
    connect(schematic, &SheetCanvas::deleteRequested, this, &MainWindow::eraseOnBoard);
    connect(schematic, &SheetCanvas::contextMenuRequested, this, &MainWindow::showBoardMenu);
    connect(schematic, &SheetCanvas::sheetMenuRequested, this, &MainWindow::showBoardTabMenu);
    connect(schematic, &SchematicView::pageShown, m_boardTree, &BoardTreePanel::select);
    connectCircuitCheck(view);
    connectFileCheck(view);
    connectLayout(view);
}

void MainWindow::makeBoardTree() {
    m_boardTree = new BoardTreePanel(this);
    const auto shown = [this] { return m_activeView ? m_activeView->board() : nullptr; };
    connect(m_boardTree, &BoardTreePanel::pagePicked, this, [shown](const QUuid& page) {
        if (BoardPage* board = shown()) {
            board->showPage(page);
        }
    });
    connect(m_boardTree, &BoardTreePanel::componentPicked, this, [this, shown](const QUuid& id) {
        if (BoardPage* board = shown(); board && !m_command) {
            board->reveal(id);
            m_boardTree->select(id); // the page that came up is not what was picked
        }
    });
    connect(m_boardTree, &BoardTreePanel::netPicked, this, [this](const QUuid& net) {
        if (board::BoardDocument* d = activeBoard(); d && !m_command) {
            d->choice().set({.nets = {net}});
        }
    });
    connect(m_boardTree, &BoardTreePanel::componentEditRequested, this, &MainWindow::editOnBoard);
    connect(m_boardTree, &BoardTreePanel::pieceRequested, this, [this](const QUuid& id, int unit) { placeNextPiece(id, unit); });
    connect(m_boardTree, &BoardTreePanel::netEditRequested, this, [this](const QUuid& net) { editNetName({}, net); });
    connect(m_boardTree, &BoardTreePanel::problemPicked, this, [this, shown](const QUuid& page, const QUuid& item) {
        if (BoardPage* board = shown(); board && !m_command) {
            board->showPage(page);
            board->schematic()->revealItem(item);
        }
    });
    connect(m_boardTree, &BoardTreePanel::pageAddRequested, this, &MainWindow::addBoardPage);
    connect(m_boardTree, &BoardTreePanel::pageEditRequested, this, [this](const QUuid& page) {
        if (const board::BoardDocument* d = activeBoard()) {
            editBoardPage(board::pageAt(d->circuit(), page));
        }
    });
    connect(m_boardTree, &BoardTreePanel::pageMoveRequested, this, [this](const QUuid& page, int by) {
        if (board::BoardDocument* d = activeBoard()) {
            d->transact(tr("Move Page"), [&](Design& design) { return movePage(design.circuit, page, board::pageAt(design.circuit, page) + by); });
        }
    });
    connectOutlineTree();
    connect(m_boardTree, &BoardTreePanel::renameRequested, this, &MainWindow::renameBoardPage);
    connect(m_boardTree, &BoardTreePanel::deleteRequested, this, &MainWindow::deleteBoardPage);
}

void MainWindow::boardSelectionChanged() {
    if (m_activeView->board()->showsSolid()) {
        solidSelectionChanged();
        return;
    }
    updateBoardCommands();
    if (activeLayout()) {
        layoutSelectionChanged();
        return;
    }
    const SchematicView* view = m_activeView->board()->schematic();
    const board::Design& design = view->document()->design();
    const int number = board::pageAt(design.circuit, view->page());
    if (view->selection().size() != 1 || number < 0) {
        showChosenInTree();
        return;
    }
    const board::Page& page = design.circuit.pages.at(number);
    const auto text = board::textOf(design, page, view->selection().front());
    const auto symbol = std::ranges::find(page.symbols, text ? text->symbol : view->selection().front(), &electrical::PlacedSymbol::id);
    if (symbol != page.symbols.end()) {
        m_boardTree->select(symbol->part);
    } else {
        showChosenInTree();
    }
}

// --- Things on a page ---------------------------------------------------------------------------------

void MainWindow::placeComponent() {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    PartDialog dialog(d->design().drafting.symbols, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    if (auto picked = dialog.picker().picked()) {
        board::Libraries::global().used(picked->key);
        startCommand(std::make_unique<PlaceCommand>(*this, std::move(*picked), [this] {
            finishCommand(true);
            placeComponent();
        }));
        updateBoardCommands();
    }
}

void MainWindow::copyFromBoard(bool cut) {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    const SchematicView* view = m_activeView->board()->schematic();
    const Design part = board::excerpt(d->design(), view->page(), view->selected());
    if (electrical::idsOn(part.circuit.pages.front()).isEmpty()) {
        showStatus(tr("A text alone cannot be copied. Select its symbol."));
        return;
    }
    auto* data = new QMimeData;
    data->setData(kCircuitOnClipboard, board::plainTextOf(part));
    QGuiApplication::clipboard()->setMimeData(data);
    if (cut) {
        eraseOnBoard();
    }
}

void MainWindow::pasteOnBoard() {
    const QMimeData* data = QGuiApplication::clipboard()->mimeData();
    auto copied = data && data->hasFormat(kCircuitOnClipboard) ? board::designFrom(data->data(kCircuitOnClipboard)) : std::nullopt;
    if (!activeBoard()) {
        return;
    }
    if (!copied || copied->circuit.pages.isEmpty()) {
        showStatus(tr("Nothing of a circuit was copied yet."));
        return;
    }
    startCommand(std::make_unique<PlaceCommand>(*this, std::move(*copied)));
    updateBoardCommands();
}

void MainWindow::turnOnBoard(bool mirror) {
    if (auto* placing = dynamic_cast<PlaceCommand*>(m_command.get())) {
        mirror ? placing->mirror() : placing->turn();
        return;
    }
    if (auto* naming = dynamic_cast<NameCommand*>(m_command.get())) {
        naming->turn();
        return;
    }
    if (board::BoardDocument* d = activeBoard()) {
        const SchematicView* view = m_activeView->board()->schematic();
        const QSet<QUuid> ids = view->selected();
        const QUuid page = view->page();
        electrical::Stretched how;
        d->transact(mirror ? tr("Mirror") : tr("Turn"), [&](Design& design) {
            return board::moveWired(design, page, ids, electrical::about(board::middleOf(design, page, ids), mirror ? 0 : 1, mirror), how);
        });
        if (!how.problem.isEmpty()) showStatus(how.problem);
    }
}

void MainWindow::eraseOnBoard() {
    if (eraseOnLayout()) {
        return;
    }
    if (board::BoardDocument* d = activeBoard()) {
        const SchematicView* view = m_activeView->board()->schematic();
        const QSet<QUuid> ids = view->selected();
        const QUuid page = view->page();
        d->transact(tr("Delete"), [&](Design& design) { return board::erase(design, page, ids); });
    }
}

void MainWindow::editOnBoard(const QUuid& id) {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    finishCommand(false);
    if (std::ranges::any_of(d->circuit().pages, [&](const board::Page& p) { return std::ranges::find(p.tables, id, &electrical::PageTable::id) != p.tables.end(); })) {
        showPartsList();
        return;
    }
    QUuid part = id;
    QString field;
    const SchematicView* view = m_activeView->board()->schematic();
    if (const int number = board::pageAt(d->circuit(), view->page()); number >= 0) {
        const board::Page& page = d->circuit().pages.at(number);
        const auto text = board::textOf(d->design(), page, id);
        const auto symbol = std::ranges::find(page.symbols, text ? text->symbol : id, &electrical::PlacedSymbol::id);
        part = symbol != page.symbols.end() ? symbol->part : part;
        field = text ? text->field : field;
    }
    const board::Component* found = board::component(d->circuit(), part);
    if (!found) {
        editNetName(id); // or it is a wire, a label or a supply
        return;
    }
    board::Component changed = *found;
    ComponentDialog dialog(d->design(), *found, field, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    dialog.apply(changed);
    const QString reference = std::exchange(changed.reference, found->reference); // it may have others in the uses of a block
    d->transact(tr("Edit %1").arg(reference), [&](Design& design) {
        const auto& all = std::as_const(design.circuit).components;
        const auto c = std::ranges::find(all, part, &board::Component::id);
        if (c == all.end()) {
            return false;
        }
        design.circuit.components[c - all.begin()] = changed;
        board::rename(design.circuit, part, reference);
        return true;
    });
}

// --- Pages --------------------------------------------------------------------------------------------

void MainWindow::addBoardPage() {
    if (board::BoardDocument* d = activeBoard()) {
        QUuid id;
        d->transact(tr("New Page"), [&](Design& design) {
            id = board::addPage(design, tr("Page %1").arg(design.circuit.pages.size() + 1));
            return true;
        });
        m_activeView->board()->showPage(id);
    }
}

void MainWindow::renameBoardPage(const QUuid& page, const QString& name) {
    if (board::BoardDocument* d = activeBoard()) {
        d->transact(tr("Rename Page"), [&](Design& design) {
            const int number = board::pageAt(design.circuit, page);
            if (number < 0 || design.circuit.pages[number].name == name) {
                return false;
            }
            design.circuit.pages[number].name = name;
            return true;
        });
    }
}

void MainWindow::deleteBoardPage(const QUuid& page) {
    board::BoardDocument* d = activeBoard();
    if (d && d->transact(tr("Delete Page"), [&](Design& design) { return deletePage(design.circuit, page); })) {
        showStatus(tr("Deleted the page and the components drawn on it alone. Ctrl+Z brings them back."));
    }
}

void MainWindow::editBoardPage(int page) {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    finishCommand(false);
    const Design& now = d->design();
    const int number = page < 0 ? board::pageAt(now.circuit, m_activeView->board()->schematic()->page()) : page;
    if (number < 0 || number >= now.circuit.pages.size()) {
        return;
    }
    drawing::DrawingModel sheets = electrical::sheetsOf(now.circuit.pages, now.drafting, now.units);
    SheetPropertiesDialog dialog(sheets, number, this, true);
    if (dialog.exec() == QDialog::Accepted) {
        dialog.apply(sheets, number);
        d->transact(tr("Page Properties"), [&](Design& design) {
            electrical::takeSheet(design.circuit.pages, design.drafting, sheets, number);
            return true;
        });
    }
}

void MainWindow::editBoardTitle() {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    finishCommand(false);
    const Design& now = d->design();
    const drawing::DrawingModel sheets = electrical::sheetsOf(now.circuit.pages, now.drafting, now.units);
    TitleBlockDialog dialog(sheets, sheets.sheets.front(), d->title(), this, true);
    if (dialog.exec() == QDialog::Accepted) {
        const std::vector<doc::CustomProperty> title = dialog.properties();
        if (const auto by = std::ranges::find(title, QStringLiteral("DrawnBy"), &doc::CustomProperty::name); by != title.end()) {
            Settings::global().set("drawing.drawnBy", by->value.toStdString()); // the next one starts with it
        }
        d->transact(tr("Edit Title Block"), [&](Design& design) {
            design.drafting.title = title;
            return true;
        });
    }
}

void MainWindow::showBoardMenu(const QPoint& global) {
    if (!activeBoard()) {
        return;
    }
    QMenu menu(this);
    const auto add = [&](std::initializer_list<const char*> ids) {
        for (const char* id : ids) {
            menu.addAction(m_registry->action(QString::fromLatin1(id)));
        }
        menu.addSeparator();
    };
    if (m_activeView->board()->schematic()->selection().isEmpty()) {
        add({"board.place", "board.paste", "board.selectAll"});
        add({"view.fit", "view.zoomArea"});
        add({"board.titleBlock", "board.page.properties", "board.page.add"});
    } else {
        if (SchematicView* view = m_activeView->board()->schematic(); view->selection().size() == 1) {
            view->addPlaces(menu, view->selection().front());
            menu.addSeparator();
        }
        addGoTo(menu);
        add({"board.edit", "board.renameNet", "board.joinBus"});
        if (m_registry->action(QStringLiteral("board.unit.swap"))->isEnabled()) {
            add({"board.unit.next", "board.unit.swap"});
        }
        add({"board.turn", "board.mirror"});
        add({"board.copy", "board.cut", "board.paste", "board.delete"});
    }
    menu.exec(global);
}

void MainWindow::showBoardTabMenu(const QPoint& global, int page) {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    const auto& pages = d->circuit().pages;
    const bool on = page >= 0 && page < pages.size();
    const QUuid id = on ? pages.at(page).id : QUuid();
    QMenu menu(this);
    const auto add = [&](const QString& text, const char* iconName, bool enabled, std::function<void()> run) {
        QAction* action = menu.addAction(iconName ? icon(QString::fromLatin1(iconName)) : QIcon(), text);
        action->setEnabled(enabled);
        connect(action, &QAction::triggered, this, std::move(run));
    };
    const auto move = [this, d, id](int by) {
        d->transact(tr("Move Page"), [&](Design& design) { return movePage(design.circuit, id, board::pageAt(design.circuit, id) + by); });
    };
    add(tr("Page Properties…"), "sheet-properties", on, [this, page] { editBoardPage(page); });
    add(tr("Rename…"), nullptr, on, [this, id, name = on ? pages.at(page).name : QString()] {
        bool ok = false;
        const QString now = QInputDialog::getText(this, tr("Rename Page"), tr("Name:"), QLineEdit::Normal, name, &ok).trimmed();
        if (ok && !now.isEmpty()) {
            renameBoardPage(id, now);
        }
    });
    add(tr("Move Left"), nullptr, on && page > 0, [move] { move(-1); });
    add(tr("Move Right"), nullptr, on && page + 1 < pages.size(), [move] { move(1); });
    menu.addSeparator();
    add(tr("New Page"), "board-page-add", true, [this] { addBoardPage(); });
    add(tr("Delete Page"), "delete", on && pages.size() > 1, [this, id] { deleteBoardPage(id); });
    menu.exec(global);
}

} // namespace bl::ui
