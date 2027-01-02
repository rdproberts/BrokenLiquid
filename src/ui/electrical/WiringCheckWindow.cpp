// The check of wiring in the main window, and its picture: --smoke-demo wiring-checks, a project with mistakes in it and the list
// beside its table. -diagram: beside the wiring diagram. -ignored: some are ignored and shown. -rules, -names: the dialog with what
// is looked for, and with the names of signals.

#include "assembly/AssemblyRebuild.h"
#include "bench/WiringCheckFixture.h"
#include "core/Settings.h"
#include "electrical/WiringDocument.h"
#include "python/Host.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/electrical/ConnectionGrid.h"
#include "ui/electrical/DiagramPanel.h"
#include "ui/electrical/WiringPanel.h"

#include <QAction>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

using namespace electrical;

WiringPanel* panelOf(DocumentView* view) { return view ? view->findChild<WiringPanel*>(QStringLiteral("WiringPanel")) : nullptr; }

// In the table, or in the diagram when that is shown. What has no wire is in the diagram alone.
void showIn(DocumentView& view, const WiringFinding& f) {
    auto* tabs = view.findChild<QTabWidget*>(QStringLiteral("wiringPages"));
    auto* table = view.findChild<QTableView*>(QStringLiteral("connectionGrid"));
    if (!tabs || !table) {
        return;
    }
    const QSet<QUuid> wires(f.wires.begin(), f.wires.end());
    const bool diagram = tabs->currentIndex() == 2 || (wires.isEmpty() && !f.pins.isEmpty());
    if (diagram) {
        tabs->setCurrentIndex(2);
        revealInDiagram(tabs, f.wires + f.pins + QList<QUuid>{f.item});
    } else if (!wires.isEmpty()) {
        tabs->setCurrentIndex(0);
    }
    selectWires(*table, wires);
}

} // namespace

void MainWindow::registerWiringCheck() {
    CommandSpec s;
    s.id = QStringLiteral("electrical.check");
    s.label = tr("Check Wiring");
    s.icon = QStringLiteral("circuit-check");
    s.tooltip = tr("List what the wires join or leave open and should not, and what does not fit. The list follows every change");
    s.checkable = true;
    m_registry->add(s, [this] {
        if (WiringPanel* panel = panelOf(activeView())) {
            panel->setVisible(m_registry->action(QStringLiteral("electrical.check"))->isChecked());
        }
    });
}

void MainWindow::updateWiringCheck() {
    WiringPanel* panel = panelOf(activeView());
    QAction* action = m_registry->action(QStringLiteral("electrical.check"));
    action->setChecked(panel && !panel->isHidden());
    if (!panel || panel->property("connected").toBool()) {
        return;
    }
    panel->setProperty("connected", true);
    DocumentView* view = activeView();
    panel->setFit([this](const Project& p) {
        std::vector<doc::DocumentBase*> open;
        for (DocumentView* other : views()) {
            open.push_back(other->base());
        }
        return fitOf(p, *m_partCache, open);
    });
    connect(panel, &WiringPanel::closed, this, [this, panel] {
        panel->hide();
        m_registry->action(QStringLiteral("electrical.check"))->setChecked(false);
    });
    connect(panel, &WiringPanel::wanted, this, [this, view = QPointer(view)](const WiringFinding& f) {
        if (!view) {
            return;
        }
        showIn(*view, f);
        if (auto* tree = m_wiringTree ? m_wiringTree->findChild<QTreeWidget*>() : nullptr; tree && view == activeView()) {
            const QUuid id = !f.wires.isEmpty() ? f.wires.front() : !f.pins.isEmpty() ? f.pins.front() : f.item;
            for (QTreeWidgetItemIterator it(tree); *it && !id.isNull(); ++it) {
                if ((*it)->data(0, Qt::UserRole + 1).toUuid() == id) {
                    tree->setCurrentItem(*it);
                    break;
                }
            }
        }
    });
    connect(panel, &WiringPanel::solidWanted, this, [this, view = QPointer(view)](const WiringFinding& f) {
        if (view) {
            if (auto* table = view->findChild<QTableView*>(QStringLiteral("connectionGrid"))) {
                selectWires(*table, {f.wires.begin(), f.wires.end()});
            }
            showHarnessPanel(); // marks what is selected in the table
        }
    });
}

void MainWindow::runWiringCheckDemo(const QString& demo) {
    addDocument(python::newDocument(kElectricalType, nextTitle(kElectricalType), newDocumentUnits(), *m_partCache));
    auto* d = activeView() ? qobject_cast<WiringDocument*>(activeView()->base()) : nullptr;
    if (!d) {
        return;
    }
    d->transact(QStringLiteral("Wiring"), [](Project& p) {
        const QUuid id = p.id;
        p = bench::rightProject(9);
        p.id = id;
        int pair = 0;
        for (const bench::WiringMistake& mistake : bench::wiringMistakes()) { // each fault once, and in a pair of its own as far as they go
            QRandomGenerator random(static_cast<quint32>(pair++));
            mistake.make(p, random);
        }
        return true;
    });
    m_registry->action(QStringLiteral("electrical.check"))->trigger();
    WiringPanel* panel = panelOf(activeView());
    if (demo.endsWith(QLatin1String("-diagram"))) {
        m_registry->action(QStringLiteral("electrical.diagram"))->trigger();
    }
    panel->select(demo.endsWith(QLatin1String("-diagram")) ? WiringFault::PinOpen : WiringFault::SupplyToGround);
    const auto found = wiringFindings(*d);
    spdlog::info("demo {}: {} ({} in all)", demo.toStdString(), summaryOf(found).toStdString(), found.size());
    if (demo.endsWith(QLatin1String("-ignored"))) {
        d->transact(QStringLiteral("Ignore"), [&](Project& p) {
            for (const WiringFinding& f : found) {
                if (f.fault == WiringFault::PinFull) {
                    ignoreFinding(p.rules.ignored, f.key, tr("Both are crimped into one ferrule"));
                }
            }
            return true;
        });
        panel->showIgnored(true);
    } else if (demo.endsWith(QLatin1String("-rules")) || demo.endsWith(QLatin1String("-names"))) {
        QTimer::singleShot(0, this, [this, names = demo.endsWith(QLatin1String("-names"))] {
            WiringRules rules;
            editWiringRules(this, rules, names ? WiringRulesTab::Names : WiringRulesTab::Weights);
        });
    }
}

} // namespace bl::ui
