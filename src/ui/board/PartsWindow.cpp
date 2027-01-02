// What the main window does with the parts of a circuit as a whole: their numbers, their pieces and the parts list.

#include "board/BoardDocument.h"
#include "board/Numbering.h"
#include "board/PageEdit.h"
#include "board/PartsTable.h"
#include "board/Pieces.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutView.h"
#include "ui/board/NumberingDialog.h"
#include "ui/board/PartsDialog.h"
#include "ui/board/PlaceCommand.h"
#include "ui/board/SchematicView.h"

#include <QCursor>
#include <QMenu>
#include <QPointer>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

// The parts list follows the pointer as the table it will be there, and a click leaves it.
class PlaceTableCommand : public InteractiveCommand, public SheetTool {
public:
    explicit PlaceTableCommand(CommandHost& host) : InteractiveCommand(host) {}

    QString id() const override { return QStringLiteral("board.parts.place"); }
    QString title() const override { return MainWindow::tr("Parts List on Page"); }
    QString iconName() const override { return QStringLiteral("parts-table"); }
    bool confirms() const override { return false; }

    void start() override {
        DocumentView* view = m_host.activeView();
        if (!view || !view->board()) {
            return;
        }
        m_view = view->board()->schematic();
        m_texts = board::textsOf(m_view->document()->design());
        m_host.panel().setMessage(MainWindow::tr("Click where its upper left corner goes. The rows that do not fit go on in the next table. Esc ends."));
        m_view->setTool(this);
        m_view->setFocus();
    }

    void sheetMoved(const SheetHit& hit) override {
        const planar::Point at = toGrid(hit.at);
        if (m_at == at || !m_view || !m_view->document()) {
            return;
        }
        m_at = at;
        const board::Design& design = m_view->document()->design();
        board::Page page = design.circuit.pages.at(board::pageAt(design.circuit, m_view->page()));
        const electrical::PageTable table{QUuid::createUuid(), at};
        page.tables.append(table);
        m_items.clear();
        for (board::LaidTable& laid : board::partsTables(design, &page, m_texts)) {
            if (laid.id == table.id) {
                m_items = std::move(laid.items);
            }
        }
    }
    void sheetLeft() override {
        m_at.reset();
        m_items.clear();
    }
    void sheetClicked(const SheetHit& hit) override {
        if (!m_view || !m_view->document()) {
            return;
        }
        const electrical::PageTable table{QUuid::createUuid(), toGrid(hit.at)};
        const QUuid page = m_view->page();
        m_view->document()->transact(title(), [&](board::Design& design) {
            design.circuit.pages[board::pageAt(design.circuit, page)].tables.append(table);
            return true;
        });
        const auto tables = board::partsTables(m_view->document()->design());
        if (const int left = tables.empty() ? 0 : tables.back().left; left > 0) {
            m_host.showStatus(MainWindow::tr("Rows that do not fit: %1. Put the list on another page as well.").arg(left), 8000);
        }
        emit finishRequested();
    }
    std::vector<drawing::Item> overlay() const override { return m_items; }

private:
    static planar::Point toGrid(drawing::P2 at) {
        const auto snap = [](double mm) {
            return static_cast<std::int64_t>(std::llround(planar::fromMm(mm) / static_cast<double>(electrical::kGrid))) * electrical::kGrid;
        };
        return {snap(at.x), snap(at.y)};
    }

    QPointer<SchematicView> m_view;
    std::shared_ptr<const board::TextTable> m_texts;
    std::optional<planar::Point> m_at;
    std::vector<drawing::Item> m_items;
};

// Selects these components where they can be seen, without leaving a page that has some of them.
void showOn(BoardPage& page, const QList<QUuid>& components) {
    const board::Design& design = page.schematic()->document()->design();
    const QSet<QUuid> wanted(components.begin(), components.end());
    if (page.showsLayout()) {
        QList<QUuid> parts;
        for (const board::Placement& p : design.layout.placements) {
            if (wanted.contains(p.component)) {
                parts << p.id;
            }
        }
        page.layout()->setSelection(parts);
        return;
    }
    const auto symbolsOn = [&](const board::Page& on) {
        QList<QUuid> symbols;
        for (const electrical::PlacedSymbol& s : on.symbols) {
            if (wanted.contains(s.part)) {
                symbols << s.id;
            }
        }
        return symbols;
    };
    const auto& pages = design.circuit.pages;
    const int shown = std::max(0, board::pageAt(design.circuit, page.schematic()->page()));
    for (int i = 0; i < pages.size(); ++i) { // the one shown first
        const board::Page& on = pages.at((shown + i) % pages.size());
        if (const QList<QUuid> symbols = symbolsOn(on); !symbols.isEmpty()) {
            page.schematic()->showPage(on.id);
            page.schematic()->setSelection(symbols);
            return;
        }
    }
    page.schematic()->clearSelection();
}

} // namespace

void MainWindow::registerParts() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QString& tip, std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.tooltip = tip;
        m_boardCommands << s.id;
        return m_registry->add(s, std::move(fn));
    };
    command("board.parts", tr("Parts List"), "parts-list", tr("All components in a table: how many of each, and their values, part numbers and footprints to edit"),
            [this] { showPartsList(); });
    command("board.numbers", tr("Number Components"), "number-parts", tr("Give the components their references again by where they stand: R1, R2 and so on"),
            [this] { numberParts(); });
    command("board.parts.place", tr("Parts List on Page"), "parts-table", tr("Put the parts list on this page as a table"),
            [this] { startCommand(std::make_unique<PlaceTableCommand>(*this)); });
    command("board.unit.next", tr("Place Next Piece"), "piece-next", tr("Place what is missing of a component drawn in several pieces, such as the next gate"),
            [this] { placeNextPiece(); });
    command("board.unit.swap", tr("Swap Pieces"), "piece-swap", tr("Let two gates of a chip, or of two chips, change places. The wires stay"), [this] { swapPieces(); });
}

void MainWindow::updatePartsCommands() {
    const board::BoardDocument* d = activeBoard();
    const SchematicView* view = d && !activeLayout() ? m_activeView->board()->schematic() : nullptr;
    const auto enable = [this](const char* id, bool on) { m_registry->action(QString::fromLatin1(id))->setEnabled(on); };
    enable("board.parts", d && !d->circuit().components.isEmpty());
    enable("board.numbers", d && !d->circuit().components.isEmpty());
    enable("board.parts.place", view != nullptr);
    enable("board.unit.next", view && !m_command && !board::waitingPieces(d->design()).empty());
    const auto swappable = [&] {
        const QList<QUuid> chosen = view->selection();
        const int page = board::pageAt(d->circuit(), view->page());
        if (chosen.isEmpty() || chosen.size() > 2 || page < 0) {
            return false;
        }
        const auto& symbols = d->circuit().pages.at(page).symbols;
        return std::ranges::all_of(chosen, [&](const QUuid& id) {
            const auto s = std::ranges::find(symbols, id, &electrical::PlacedSymbol::id);
            const board::Component* c = s == symbols.end() ? nullptr : board::component(d->circuit(), s->part);
            const electrical::Symbol* symbol = c ? d->design().symbols->find(c->symbol) : nullptr;
            return symbol && symbol->units.size() > 1;
        });
    };
    enable("board.unit.swap", view && !m_command && swappable());
}

void MainWindow::showPartsList(const QSet<QUuid>& components) {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    finishCommand(false);
    BoardPage* page = m_activeView->board();
    PartsDialog dialog(*d, [page](const QList<QUuid>& some) { showOn(*page, some); }, this);
    if (!components.isEmpty()) {
        dialog.choose(components);
    }
    dialog.exec();
}

void MainWindow::numberParts() {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    finishCommand(false);
    BoardPage* page = m_activeView->board();
    NumberingDialog dialog(*d, [page](const QList<QUuid>& components) { showOn(*page, components); }, this);
    dialog.exec();
}

void MainWindow::placeNextPiece(QUuid component, int unit) {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    const board::Design& design = d->design();
    m_activeView->board()->showLayout(false);
    const auto waiting = board::waitingPieces(design);
    if (component.isNull()) {
        const SchematicView* view = m_activeView->board()->schematic();
        const auto& symbols = design.circuit.pages.at(std::max(0, board::pageAt(design.circuit, view->page()))).symbols;
        for (const QUuid& id : view->selection()) { // the one that is selected, if something is missing of it
            const auto s = std::ranges::find(symbols, id, &electrical::PlacedSymbol::id);
            if (s != symbols.end() && std::ranges::any_of(waiting, [&](const auto& w) { return w.first == s->part; })) {
                component = s->part;
                break;
            }
        }
    }
    if (component.isNull() && waiting.size() == 1) {
        component = waiting.front().first;
    }
    if (component.isNull()) {
        QMenu menu(this);
        for (const auto& [id, units] : waiting) {
            const board::Component& c = *board::component(design.circuit, id);
            for (const int free : units) {
                menu.addAction(c.value.isEmpty() ? board::nameOf(design, c, free) : tr("%1: %2").arg(board::nameOf(design, c, free), c.value))
                    ->setData(QVariant::fromValue(std::pair(id, free)));
            }
        }
        const QAction* chosen = menu.exec(QCursor::pos());
        if (!chosen) {
            return;
        }
        std::tie(component, unit) = chosen->data().value<std::pair<QUuid, int>>();
    }
    if (board::freePieces(design, component).isEmpty()) {
        showStatus(tr("All pieces of it are placed."));
        return;
    }
    startCommand(std::make_unique<PlaceCommand>(*this, design, component, unit));
    updateBoardCommands();
}

void MainWindow::swapPieces() {
    board::BoardDocument* d = activeBoard();
    if (!d || activeLayout()) {
        return;
    }
    const board::Design& design = d->design();
    const SchematicView* view = m_activeView->board()->schematic();
    const QList<QUuid> chosen = view->selection();
    const auto& page = design.circuit.pages.at(std::max(0, board::pageAt(design.circuit, view->page())));
    const auto pieceOf = [&](const QUuid& id) {
        const auto s = std::ranges::find(page.symbols, id, &electrical::PlacedSymbol::id);
        return s == page.symbols.end() ? board::SymbolPiece{} : board::SymbolPiece{s->part, s->unit, page.id, s->id};
    };
    if (chosen.isEmpty()) {
        return;
    }
    const QUuid one = chosen.front();
    board::SymbolPiece with;
    if (chosen.size() == 2) {
        with = pieceOf(chosen.back());
    } else {
        const std::vector<board::SymbolPiece> all = board::swapsFor(design, one);
        if (all.empty()) {
            showStatus(tr("No other piece in the circuit has the same pins."));
            return;
        }
        QMenu menu(this);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const board::SymbolPiece& piece = all[i];
            const QString name = board::nameOf(design, *board::component(design.circuit, piece.component), piece.unit);
            const int on = board::pageAt(design.circuit, piece.page);
            menu.addAction(on < 0 ? tr("%1, not placed yet").arg(name) : tr("%1 on %2").arg(name, design.circuit.pages.at(on).name))->setData(static_cast<int>(i));
        }
        const QAction* picked = menu.exec(QCursor::pos());
        if (!picked) {
            return;
        }
        with = all[static_cast<std::size_t>(picked->data().toInt())];
    }
    board::Swapped swapped;
    d->transact(tr("Swap Pieces"), [&](board::Design& next) {
        swapped = board::swapPieces(next, one, with);
        return swapped.problem.isEmpty();
    });
    if (!swapped.problem.isEmpty()) {
        showStatus(swapped.problem);
    } else if (!swapped.leftOver.isEmpty()) {
        showStatus(tr("%1 is not used any more and has been taken out. Ctrl+Z brings it back.").arg(swapped.leftOver.join(QStringLiteral(", "))), 8000);
    }
}

} // namespace bl::ui
