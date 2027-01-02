#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "core/Settings.h"
#include "doc/Document.h"
#include "drawing/DrawingDocument.h"
#include "electrical/ConnectionTable.h"
#include "electrical/Harness.h"
#include "electrical/WiringDocument.h"
#include "python/Host.h"
#include "ui/CommandBar.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/electrical/ConnectionGrid.h"
#include "ui/electrical/ConnectorTools.h"
#include "ui/electrical/DiagramPanel.h"
#include "ui/electrical/HarnessViewCommand.h"
#include "ui/electrical/ReportPanel.h"
#include "ui/electrical/WiringPanel.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {
namespace {
using namespace electrical;

WiringDocument* wiring(DocumentView* view) {
    return view ? qobject_cast<WiringDocument*>(view->base()) : nullptr;
}

QWidget* wiringPage(doc::DocumentBase* base, QWidget* parent) {
    auto& project = *static_cast<WiringDocument*>(base);
    auto* page = new QSplitter(parent);
    auto* tabs = new QTabWidget(page);
    tabs->setObjectName("wiringPages");
    tabs->addTab(connectionGrid(project, tabs), QObject::tr("Connections"));
    tabs->addTab(reportPanel(project, tabs), QObject::tr("Reports"));
    tabs->addTab(diagramPanel(project, tabs), QObject::tr("Wiring Diagram"));
    auto* check = new WiringPanel(project, page);
    check->hide();
    page->setStretchFactor(0, 1);
    page->setSizes({900, 340});
    page->setFocusProxy(tabs);
    return page;
}

class WiringTree : public QSplitter {
public:
    WiringTree() : QSplitter(Qt::Vertical), tree(new QTreeWidget), properties(new QPlainTextEdit) {
        deferred.setSingleShot(true);
        connect(&deferred, &QTimer::timeout, this, [this] { refresh(); });
        tree->setHeaderHidden(true);
        properties->setReadOnly(true);
        addWidget(tree);
        addWidget(properties);
        setStretchFactor(0, 1);
        setSizes({420, 135});
        connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
            properties->setPlainText(item ? item->data(0, Qt::UserRole).toString() : QString());
        });
    }

    void follow(WiringDocument* d) {
        if (d) d->lookAtBoards(); // one may have been edited in another tab
        if (document == d) return;
        disconnect(connection);
        disconnect(boardConnection);
        disconnect(titleConnection);
        document = d;
        if (d) {
            connection = connect(d, &doc::DocumentBase::modelChanged, this, [this] {
                // Do not rebuild thousands of tree items between keystrokes in the table.
                if (document->project().wires.size() > 500) deferred.start(300);
                else refresh();
            });
            titleConnection = connect(d, &doc::DocumentBase::titleChanged, this, [this] { refresh(); });
            boardConnection = connect(d, &WiringDocument::boardsChanged, this, [this] { deferred.start(0); });
        }
        refresh();
    }

private:
    void refresh() {
        const auto* selected = tree->currentItem();
        const auto current = selected ? selected->data(0, Qt::UserRole + 1).toUuid() : QUuid{};
        // An edit leaves open what is open: the groups by their place, the devices by id.
        QSet<int> closed;
        QSet<QUuid> open;
        if (const auto* before = tree->topLevelItem(0); before && document && shown == document->fileId()) {
            for (int i = 0; i < before->childCount(); ++i) {
                if (!before->child(i)->isExpanded()) closed.insert(i);
                for (int k = 0; k < before->child(i)->childCount(); ++k) {
                    const auto* item = before->child(i)->child(k);
                    if (item->isExpanded()) open.insert(item->data(0, Qt::UserRole + 1).toUuid());
                }
            }
        }
        const int scrolled = tree->verticalScrollBar()->value();
        const bool same = document && shown == document->fileId();
        tree->clear();
        shown = document ? document->fileId() : QUuid{};
        if (!document) return;
        const auto& p = document->project();
        const auto add = [&](QTreeWidgetItem* parent, const QString& name, const QUuid& id, const QString& detail) {
            auto* item = new QTreeWidgetItem(parent, {name});
            item->setData(0, Qt::UserRole, detail);
            item->setData(0, Qt::UserRole + 1, id);
            if (!id.isNull() && id == current) tree->setCurrentItem(item);
            return item;
        };
        auto* root = tree->invisibleRootItem();
        const auto assembly = p.assembly.id.isNull() ? tr("No assembly linked") : p.assembly.path;
        auto* project = add(root, document->title(), p.id, assembly + "\n" + document->assemblyProblem());
        const auto group = [&](const QString& name, qsizetype size) {
            const auto title = tr("%1 (%2)").arg(name).arg(size);
            return add(project, title, {}, title);
        };
        auto* devices = group(tr("Devices"), p.devices.size());
        QHash<QUuid, QString> ends, numbers;
        const auto signal = [&](const QUuid& id) {
            const auto* connected = document->connections().of(id);
            return connected ? connected->name : QString();
        };
        QHash<QUuid, QStringList> boards; // what is different there, by device and by pin
        for (const auto& change : document->boardChanges()) {
            boards[change.device] << textOf(p, change);
            if (!change.pin.isNull()) boards[change.pin] << textOf(p, change);
        }
        for (const auto& device : p.devices) {
            const auto problem = document->boardProblems().value(device.id);
            const auto different = boards.value(device.id);
            auto detail = tr("Device %1\nPart number   %2\nPins   %3\nSymbol   %4")
                              .arg(device.tag, device.partNumber).arg(device.pins.size()).arg(device.symbol);
            if (!device.board.id.isNull()) detail = tr("Circuit board %1\nFile   %2\nConnector pins   %3").arg(device.tag, device.board.path).arg(device.pins.size());
            if (!problem.isEmpty()) detail += "\n" + problem;
            if (!different.isEmpty()) detail += "\n" + tr("Different on the board:") + "\n" + different.join("\n");
            auto* node = add(devices, !problem.isEmpty() ? tr("%1  (board missing)").arg(device.tag) : different.isEmpty() ? device.tag : tr("%1  (out of date)").arg(device.tag),
                             device.id, detail);
            for (const auto& pin : device.pins) {
                const auto name = tr("%1 pin %2").arg(device.tag, pin.number);
                ends.insert(pin.id, name);
                const auto now = boards.value(pin.id);
                auto text = pin.number + "  " + pin.name;
                if (!pin.signal.isEmpty() && pin.signal != pin.name) text += "  " + pin.signal;
                add(node, now.isEmpty() ? text : tr("%1  (out of date)").arg(text), pin.id,
                    tr("%1\n%2\nSignal   %3").arg(name, pin.name, pin.signal.isEmpty() ? signal(pin.id) : pin.signal) + (now.isEmpty() ? QString() : "\n" + now.join("\n")));
            }
        }
        auto* splices = group(tr("Splices"), p.splices.size());
        for (const auto& s : p.splices) {
            ends.insert(s.id, s.tag);
            add(splices, s.tag, s.id, tr("Splice %1\nSignal   %2").arg(s.tag, signal(s.id)));
        }
        auto* wires = group(tr("Wires"), p.wires.size());
        for (const auto& w : p.wires) {
            numbers.insert(w.id, w.number);
            add(wires, w.number, w.id, tr("Wire %1\nFrom   %2\nTo   %3\nSignal   %4\nType   %5\n%6")
                .arg(w.number, ends.value(w.from, tr("Open")), ends.value(w.to, tr("Open")), signal(w.id), w.type, w.note));
        }
        const auto list = [&](const QList<QUuid>& ids) {
            QStringList rows;
            for (const auto& id : ids) rows << numbers.value(id);
            return rows.join(QStringLiteral(", "));
        };
        auto* cables = group(tr("Cables"), p.cables.size());
        for (const auto& c : p.cables) {
            add(cables, c.tag, c.id, tr("Cable %1\nType   %2\nCores   %3").arg(c.tag, c.type, list(c.cores)));
        }
        auto* harnesses = group(tr("Harnesses"), p.harnesses.size());
        for (const auto& h : p.harnesses) {
            add(harnesses, h.name, h.id, tr("Harness %1\nWires   %2\nPart   %3").arg(h.name, list(h.wires), h.part.path));
        }
        project->setExpanded(true);
        for (int i = 0; i < project->childCount(); ++i) project->child(i)->setExpanded(!closed.contains(i));
        for (int i = 0; i < devices->childCount(); ++i) {
            if (open.contains(devices->child(i)->data(0, Qt::UserRole + 1).toUuid())) devices->child(i)->setExpanded(true);
        }
        if (!tree->currentItem()) tree->setCurrentItem(project);
        if (same) tree->verticalScrollBar()->setValue(scrolled);
    }

    QTimer deferred;
    QPointer<WiringDocument> document;
    QUuid shown; // whose items are in the tree
    QMetaObject::Connection connection, titleConnection, boardConnection;
    QTreeWidget* tree;
    QPlainTextEdit* properties;
};
// What is different on the boards, and with the button it is taken over.
void showBoardChanges(WiringDocument& d, QWidget* parent) {
    d.lookAtBoards();
    QStringList lines;
    bool any = false;
    for (const auto& device : d.project().devices)
        if (const auto why = d.boardProblems().value(device.id); !why.isEmpty()) lines << device.tag + ": " + why;
    for (const auto& change : d.boardChanges()) {
        const bool stays = change.kind == BoardChange::Kind::Gone && !change.wires.isEmpty();
        any |= !stays;
        lines << textOf(d.project(), change) + (stays ? QObject::tr(". Move them to another pin") : QString());
    }
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Update from Board"));
    dialog.resize(620, 340);
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QLabel(lines.isEmpty() ? QObject::tr("The boards are as this project knows them.")
                                            : QObject::tr("This is different on the boards. Look at the wires named before you go on: they stay on their pins."));
    text->setWordWrap(true);
    layout->addWidget(text);
    auto* list = new QListWidget;
    list->setWordWrap(true);
    list->addItems(lines);
    list->setVisible(!lines.isEmpty());
    layout->addWidget(list, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* update = buttons->addButton(QObject::tr("Update"), QDialogButtonBox::AcceptRole);
    update->setEnabled(any);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) d.updateBoards();
}
} // namespace

void MainWindow::runConnectionTableDemo(bool previewImport) {
    addDocument(python::newDocument(kElectricalType, nextTitle(kElectricalType), newDocumentUnits(), *m_partCache));
    auto* d = wiring(activeView());
    if (!d) return;
    if (previewImport) return showWiringImport(*d, this);
    auto sheet = table::read("Wire,From,To,Colour,Size,Signal,Cable,Core,Harness,Note\n"
                             "W1,J1.1,M1.U,RD,0.75,Drive,C1,1,Motor,Phase U\n"
                             "W2,J1.2,M1.V,BU,0.75,Return,C1,2,Motor,Phase V\n"
                             "W3,J1.1,J2.1,RD,0.5,Drive,,,Motor,Monitor\n");
    auto result = table::preview(d->project(), sheet.mapped());
    if (!result.issues.empty()) {
        spdlog::error("demo connection-table: {}", result.issues.front().reason.toStdString());
        return;
    }
    d->transact(tr("Import connections"), [&](Project& p) { p = result.project; return true; });
    auto* view = activeView()->findChild<QTableView*>("connectionGrid");
    if (view && view->model()) {
        auto* grid = view->model();
        grid->setData(grid->index(0, table::Colour), QStringLiteral("bad colour"));
        const bool marked = grid->index(0, table::Colour).data(Qt::BackgroundRole).isValid();
        grid->setData(grid->index(0, table::Colour), QStringLiteral("GN"));
        d->undo();
        spdlog::info("demo connection-table: {} wires, {} devices, {} signals, error marked {}, undo {}",
                     d->project().wires.size(), d->project().devices.size(), d->connections().groups.size(),
                     marked, grid->index(0, table::Colour).data().toString().toStdString());
    }
}

void MainWindow::registerElectrical() {
    registerRouteCuts();
    registerRouteCable();
    registerWiringCheck();
    m_registry->add({"drawing.harness", tr("Harness View"), tr("Lay out a saved route on the sheet"), "pipe"}, [this] {
        if (!activeDrawing() || m_command) return;
        QStringList parts;
        for (auto* view : views())
            if (view->document() && view->document()->model().routeCount && !view->base()->filePath().isEmpty())
                parts << view->base()->filePath();
        startCommand(harnessViewCommand(*this, parts));
    });
    m_registry->add({"electrical.data", tr("Electrical Data"), tr("Set connector details and pin labels"), "connection-point"},
                    [this] { if (auto* part = activeDocument()) editElectrical(this, *part); });
    m_registry->add({"electrical.insert", tr("Insert Connector"), tr("Find connectors, terminals and cables"), "new-part"},
                    [this] {
        if (const auto* a = activeAssembly()) {
            const auto file = chooseConnector(this, *a);
            if (!file.isEmpty()) insertComponent(file);
        }
    });
    m_registry->add({"electrical.plug", tr("Plug / Unplug"), tr("Join or release a connector pair"), "connection-point"},
                    [this] { if (auto* a = activeAssembly()) choosePair(this, *a); });
    m_registry->add({"electrical.harness", tr("Harness"), tr("Match devices and show wires in the assembly (Preview)"), "route-cable"},
                    [this] { showHarnessPanel(); });
    registerDocumentView(kElectricalType, {wiringPage, {}, {}, {}});
    m_registry->add({"electrical.diagram", tr("Wiring Diagram"), tr("Arrange the project's wires and devices on sheets"), "wiring-diagram"}, [this] {
        if (wiring(activeView()))
            if (auto* tabs = activeView()->findChild<QTabWidget*>("wiringPages")) tabs->setCurrentIndex(2);
    });
    m_registry->add({"electrical.reports", tr("Reports"), tr("View parts and wiring tables or export a report"), "new-electrical"}, [this] {
        if (wiring(activeView()))
            if (auto* tabs = activeView()->findChild<QTabWidget*>("wiringPages")) tabs->setCurrentIndex(1);
    });
    m_registry->add({"file.new.electrical", tr("New Wiring Project"), tr("Start a wiring project (preview)"), "new-electrical"},
                    [this] {
        addDocument(python::newDocument(kElectricalType, nextTitle(kElectricalType), newDocumentUnits(), *m_partCache));
    });
    m_registry->add({"electrical.device", tr("Add Device"), tr("Add a device to this project"), "new-electrical"}, [this] {
        QPointer<WiringDocument> d = wiring(activeView());
        if (!d) return;
        const auto tag = QInputDialog::getText(this, tr("Add Device"), tr("Device tag"), QLineEdit::Normal,
                                               nextTag(d->project(), QStringLiteral("D"))).trimmed();
        if (!d || tag.isEmpty()) return;
        try {
            d->transact(tr("Add Device"), [&](Project& p) {
                p = addDevice(std::move(p), Device{.tag = tag});
                return true;
            });
        } catch (const std::runtime_error& e) {
            QMessageBox::warning(this, tr("Add Device"), QString::fromUtf8(e.what()));
        }
    });
    m_registry->add({"electrical.board", tr("Add Board…"), tr("Add a circuit board with the pins of its connectors and their signals"), "tree-board"}, [this] {
        QPointer<WiringDocument> d = wiring(activeView());
        if (!d) return;
        const auto file = QFileDialog::getOpenFileName(this, tr("Add Board"), QFileInfo(d->filePath()).absolutePath(),
                                                       tr("Circuit boards and parts that hold one (*.blpcb *.blpart)"));
        if (!d || file.isEmpty()) return;
        try {
            d->transact(tr("Add Board"), [&](Project& p) {
                p = addBoard(std::move(p), file);
                return true;
            });
            const auto& added = d->project().devices.back();
            showStatus(tr("%1 has %n connector pin(s). Connect them as %2.", nullptr, int(added.pins.size())).arg(added.tag, added.tag + "." + added.pins.front().number), 12000);
        } catch (const std::runtime_error& e) {
            QMessageBox::warning(this, tr("Add Board"), QString::fromUtf8(e.what()));
        }
    });
    m_registry->add({"electrical.boards", tr("Update from Board…"), tr("See what is different on the boards of this project and take it over"), "board-update"}, [this] {
        if (QPointer<WiringDocument> d = wiring(activeView())) showBoardChanges(*d, this);
    });
    m_registry->add({"electrical.link", tr("Link Assembly"), tr("Choose the assembly this wiring belongs to"), "new-assembly"},
                    [this] {
        QPointer<WiringDocument> d = wiring(activeView());
        if (!d) return;
        const auto file = QFileDialog::getOpenFileName(this, tr("Link Assembly"), d->project().assembly.path,
                                                       tr("BrokenLiquid assemblies (*.blasm)"));
        if (!d || file.isEmpty()) return;
        const auto id = assembly::partFileId(file);
        if (id.isNull()) {
            QMessageBox::warning(this, tr("Link Assembly"), tr("Choose a saved BrokenLiquid assembly."));
            return;
        }
        d->transact(tr("Link Assembly"), [&](Project& p) {
            p.assembly = {id, file};
            return true;
        });
    });
}

bool MainWindow::offersConnectors() {
    if (wiring(activeView()) || Settings::global().get<bool>("ui.previewElectrical", false)) return true;
    if (const auto* part = activeDocument()) return part->model().electrical != doc::ElectricalData{};
    const auto* assembly = activeAssembly();
    return assembly && std::ranges::any_of(assembly->model().components, [](const auto& c) {
        return c.part && !c.suppressed && !c.part->electrical.spec.kind.isEmpty();
    });
}

void MainWindow::showElectrical() {
    auto* d = wiring(activeView());
    auto* part = activeDocument();
    // The connectors of a board are there in any case: they alone do not bring the tools for cables up.
    const auto own = [](const doc::BuiltConnection& c) { return c.owner.isNull(); };
    const bool harness = part && (part->model().routeCount || std::ranges::any_of(part->model().connections, own));
    const auto* assembly = activeAssembly();
    const bool connections = assembly && std::ranges::any_of(assembly->model().components, [&](const auto& c) {
        return c.part && !c.suppressed && (std::ranges::any_of(c.part->connections, own) || c.part->routeCount);
    });
    const auto* saved = part ? harnessFeature(part->model()) : nullptr;
    bool stale = false;
    if (saved) {
        for (auto* view : views())
            if (const auto* project = wiring(view); project && project->fileId() == saved->route->snapshot->project)
                stale = harnessStale(project->project(), part->model());
    }
    const bool offer = d || Settings::global().get<bool>("ui.previewElectrical", false);
    auto* sheet = activeDrawing();
    auto* flat = m_registry->action("drawing.harness");
    const bool hasHarness = sheet && std::ranges::any_of(sheet->model().sheets, [](const auto& page) {
        return std::ranges::any_of(page.views, [](const auto& v) { return v.kind == drawing::ViewKind::Harness; });
    });
    const bool routeOpen = sheet && std::ranges::any_of(views(), [](const auto* view) {
        return view->document() && view->document()->model().routeCount;
    });
    flat->setVisible(sheet && (offer || hasHarness || routeOpen));
    flat->setEnabled(sheet && !m_command);
    const bool connectors = offersConnectors();
    for (const auto& id : {"electrical.data", "electrical.insert", "electrical.plug"}) {
        auto* action = m_registry->action(QLatin1String(id));
        action->setVisible(connectors);
        action->setEnabled(QLatin1String(id) == "electrical.data" ? part != nullptr : assembly != nullptr);
    }
    auto* panel = m_registry->action("electrical.harness");
    panel->setVisible(offer || saved);
    panel->setEnabled(d || saved || assembly);
    panel->setText(stale ? tr("Harness out of date") : tr("Harness"));
    auto* route = m_registry->action("electrical.route");
    route->setVisible(offer || harness || connections); // the tab itself stays as chosen in Options
    route->setEnabled(part || activeAssembly());
    auto* create = m_registry->action(QStringLiteral("file.new.electrical"));
    const bool changed = create->isVisible() != offer;
    create->setVisible(offer);
    for (const auto& id : {"electrical.device", "electrical.board", "electrical.boards", "electrical.link", "electrical.reports", "electrical.diagram", "electrical.check"}) {
        auto* a = m_registry->action(QLatin1String(id));
        a->setVisible(offer);
        a->setEnabled(d != nullptr);
    }
    updateWiringCheck();
    offerSymbolEditor();
    if (changed) refreshCommandSearch();
    if (connectors && m_electricalTab < 0) {
        m_electricalTab = m_commandBar->addTab(tr("Electrical"));
        m_commandBar->addGroup(m_electricalTab, {"file.new.electrical", "electrical.device", "electrical.board", "electrical.boards", "electrical.link", "electrical.diagram", "electrical.reports", "electrical.check"});
        m_commandBar->addGroup(m_electricalTab, {"electrical.harness", "electrical.route", "electrical.symbol"});
        m_commandBar->addGroup(m_electricalTab, {"electrical.data", "electrical.insert", "electrical.plug"});
    }
    m_commandBar->setTabVisible(m_electricalTab, connectors);
    if (d && !m_wiringTree) {
        m_wiringTree = new WiringTree;
        m_treeStack->addWidget(m_wiringTree);
    }
    if (m_wiringTree) static_cast<WiringTree*>(m_wiringTree)->follow(d);
    if (!d) return;
    m_treeStack->setCurrentWidget(m_wiringTree);
    m_managerTabs->setTabToolTip(0, tr("Wiring Tree"));
    m_commandBar->setCurrentTab(m_electricalTab);
    for (int tab : {m_featuresTab, m_sketchTab, m_evaluateTab}) m_commandBar->setTabVisible(tab, false);
}

void MainWindow::setElectricalUnits(const Units& units) {
    if (auto* d = wiring(activeView())) {
        d->transact(tr("Change Units"), [&](Project& p) {
            p.units = units;
            return true;
        });
    }
}

} // namespace bl::ui
