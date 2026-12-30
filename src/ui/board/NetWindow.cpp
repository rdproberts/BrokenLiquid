// What the main window does for the names of nets, the supplies and the buses of a circuit.

#include "board/BoardDocument.h"
#include "board/PageEdit.h"
#include "electrical/BusName.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/LayoutView.h"
#include "ui/board/NetCommands.h"
#include "ui/board/NetDialog.h"
#include "ui/board/WireCommand.h"

#include <algorithm>

namespace bl::ui {

void MainWindow::registerNets() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, const QString& tip,
                                std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.tooltip = tip;
        m_boardCommands << s.id;
        m_registry->add(s, std::move(fn));
    };
    const auto name = [this](NameCommand::Kind kind, bool ground = false) {
        startCommand(std::make_unique<NameCommand>(*this, kind, ground));
        updateBoardCommands();
    };
    using Kind = NameCommand::Kind;
    command("board.label", tr("Net Label"), "net-label", QKeySequence(Qt::Key_L), tr("Name a wire, a pin or a bus. Wires with one name are one net"),
            [=] { name(Kind::Label); });
    command("board.supply", tr("Supply"), "supply", QKeySequence(Qt::Key_V), tr("Place a supply such as +3V3, on a wire, a pin or by itself"),
            [=] { name(Kind::Supply); });
    command("board.ground", tr("Ground"), "supply-ground", QKeySequence(Qt::Key_G), tr("Place a ground"), [=] { name(Kind::Supply, true); });
    command("board.noConnect", tr("Not Connected"), "not-connected", QKeySequence(Qt::Key_N), tr("Mark a pin that stays open on purpose"),
            [=] { name(Kind::Mark); });
    command("board.bus", tr("Bus"), "schematic-bus", QKeySequence(Qt::Key_U), tr("Draw one thick line for several signals, such as D[0..7]"),
            [this] { startCommand(std::make_unique<WireCommand>(*this, true)); });
    command("board.joinBus", tr("Join Bus to Pins"), "bus-join", QKeySequence(Qt::Key_J),
            tr("Join all signals of a bus to the pins of a chip in one go, in order or the other way round"),
            [this] { startCommand(std::make_unique<BusJoinCommand>(*this)); });
    command("board.renameNet", tr("Rename Net"), "rename-net", QKeySequence(Qt::Key_F2),
            tr("Give the selected net or bus another name on all pages, after a look at the places"), [this] { renameSelectedNet(); });
    command("board.supplies", tr("Your Supplies"), "supply-list", {}, tr("The supplies and grounds that are offered, and their symbols"), [this] {
        if (const board::BoardDocument* d = activeBoard()) {
            SupplyDialog(d->design(), this).exec();
        }
    });
}

void MainWindow::updateNetCommands() {
    const board::BoardDocument* d = activeBoard();
    const SchematicView* view = d && !activeLayout() ? m_activeView->board()->schematic() : nullptr;
    const auto enable = [this](const char* id, bool on) { m_registry->action(QString::fromLatin1(id))->setEnabled(on); };
    for (const char* id : {"board.label", "board.supply", "board.ground", "board.noConnect", "board.bus", "board.joinBus"}) {
        enable(id, view != nullptr); // from one to the next without Esc
    }
    enable("board.supplies", d && !m_command);
    enable("board.renameNet", d && !m_command);
}

// What is selected on the page, or on the board, or else in the tree.
void MainWindow::renameSelectedNet() {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    if (const LayoutView* layout = activeLayout()) {
        if (const QSet<QUuid> nets = board::netsOf(d->design().layout, layout->selected()); nets.size() == 1) {
            editNetName({}, *nets.begin());
            return;
        }
    } else {
        for (const QUuid& id : m_activeView->board()->schematic()->selection()) {
            if (editNetName(id)) {
                return;
            }
        }
    }
    if (const QUuid net = m_boardTree->net(); !net.isNull()) {
        editNetName({}, net);
        return;
    }
    showStatus(tr("Select a wire, a label, a supply or a bus, or a net in the tree."));
}

// `item`: a label, a supply, or a wire. False: it is none, or has no net yet.
bool MainWindow::editNetName(const QUuid& item, QUuid net) {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return false;
    }
    SchematicView* view = m_activeView->board()->schematic();
    const QUuid shown = view->page();
    QUuid named; // the label or supply
    if (const int number = board::pageAt(d->circuit(), shown); number >= 0 && !item.isNull()) {
        const board::Page& page = d->circuit().pages[number];
        const auto line = std::ranges::find(page.lines, item, &electrical::Line::id);
        if (line != page.lines.end() && line->bus) { // a bus: by the first of its names
            for (const electrical::Label& l : page.labels) {
                if (electrical::isBus(l.text) && electrical::busNamesAt(page, item).value(0) == l.text &&
                    electrical::busNamesAt(page, l.id) == electrical::busNamesAt(page, item)) {
                    named = l.id;
                }
            }
            if (named.isNull()) {
                showStatus(tr("This bus has no name yet. Place a label such as D[0..7] on it (L)."), 6000);
                return true;
            }
        } else if (std::ranges::any_of(page.labels, [&](const electrical::Label& l) { return l.id == item; }) ||
                   std::ranges::any_of(page.supplies, [&](const electrical::Supply& s) { return s.id == item; })) {
            named = item;
        }
        net = net.isNull() ? board::netOf(d->design(), d->drawn(), shown, item) : net;
    }
    if (named.isNull() && net.isNull()) {
        return false;
    }
    finishCommand(false);
    NetDialog dialog(d->design(), shown, named, net, [this, view](const QUuid& page, const QUuid& place) {
        m_activeView->board()->showPage(page);
        view->revealItem(place);
    }, this);
    const bool layout = activeLayout() != nullptr;
    const bool done = dialog.exec() == QDialog::Accepted;
    if (view->page() != shown || layout) { // a place that was looked at may be on another page
        m_activeView->board()->showPage(shown);
        m_activeView->board()->showLayout(layout);
    }
    if (done) {
        const board::Design next = dialog.result();
        d->transact(dialog.label(), [&](board::Design& design) {
            design = next;
            return true;
        });
    }
    return true;
}

} // namespace bl::ui
