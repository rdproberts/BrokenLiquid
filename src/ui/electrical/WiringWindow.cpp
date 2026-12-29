#include "assembly/AssemblyRebuild.h"
#include "core/Settings.h"
#include "electrical/WiringDocument.h"
#include "python/Host.h"
#include "ui/CommandBar.h"
#include "ui/CommandRegistry.h"
#include "ui/MainWindow.h"

#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTreeWidget>

namespace bl::ui {
namespace {
using namespace electrical;

WiringDocument* wiring(DocumentView* view) {
    return view ? qobject_cast<WiringDocument*>(view->base()) : nullptr;
}

QWidget* wiringPage(doc::DocumentBase* base, QWidget* parent) {
    auto* page = new QLabel(parent);
    page->setTextFormat(Qt::PlainText);
    page->setAlignment(Qt::AlignCenter);
    page->setWordWrap(true);
    page->setMargin(44);
    page->setFocusPolicy(Qt::StrongFocus);
    auto* d = static_cast<WiringDocument*>(base);
    const auto update = [page, d] {
        QString text = d->project().devices.empty()
                           ? MainWindow::tr("Choose Add Device on the Electrical tab to start your wiring project.")
                           : MainWindow::tr("Select an item in the wiring tree to see its properties.");
        if (!d->assemblyProblem().isEmpty()) text.prepend(d->assemblyProblem() + QStringLiteral("\n\n"));
        page->setText(text);
    };
    QObject::connect(d, &doc::DocumentBase::modelChanged, page, update);
    update();
    return page;
}

class WiringTree : public QSplitter {
public:
    WiringTree() : QSplitter(Qt::Vertical), tree(new QTreeWidget), properties(new QPlainTextEdit) {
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
        if (document == d) return;
        disconnect(connection);
        disconnect(titleConnection);
        document = d;
        if (d) {
            connection = connect(d, &doc::DocumentBase::modelChanged, this, [this] { refresh(); });
            titleConnection = connect(d, &doc::DocumentBase::titleChanged, this, [this] { refresh(); });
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
        for (const auto& device : p.devices) {
            auto* node = add(devices, device.tag, device.id,
                             tr("Device %1\nPart number   %2\nPins   %3\nSymbol   %4")
                                 .arg(device.tag, device.partNumber).arg(device.pins.size()).arg(device.symbol));
            for (const auto& pin : device.pins) {
                const auto name = tr("%1 pin %2").arg(device.tag, pin.number);
                ends.insert(pin.id, name);
                add(node, pin.number + "  " + pin.name, pin.id,
                    tr("%1\n%2\nSignal   %3").arg(name, pin.name, signal(pin.id)));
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

    QPointer<WiringDocument> document;
    QUuid shown; // whose items are in the tree
    QMetaObject::Connection connection, titleConnection;
    QTreeWidget* tree;
    QPlainTextEdit* properties;
};
} // namespace

void MainWindow::registerElectrical() {
    registerDocumentView(kElectricalType, {wiringPage, {}, {}, {}});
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

void MainWindow::showElectrical() {
    auto* d = wiring(activeView());
    const bool offer = d || Settings::global().get<bool>("ui.previewElectrical", false);
    auto* create = m_registry->action(QStringLiteral("file.new.electrical"));
    const bool changed = create->isVisible() != offer;
    create->setVisible(offer);
    for (const auto& id : {"electrical.device", "electrical.link"}) {
        auto* a = m_registry->action(QLatin1String(id));
        a->setVisible(offer);
        a->setEnabled(d != nullptr);
    }
    offerSymbolEditor();
    if (changed) refreshCommandSearch();
    if (offer && m_electricalTab < 0) {
        m_electricalTab = m_commandBar->addTab(tr("Electrical"));
        m_commandBar->addGroup(m_electricalTab, {"file.new.electrical", "electrical.device", "electrical.link"});
        m_commandBar->addGroup(m_electricalTab, {"electrical.symbol"});
    }
    m_commandBar->setTabVisible(m_electricalTab, offer);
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
