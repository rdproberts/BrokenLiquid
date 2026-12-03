#include "ui/InterferenceCommand.h"

#include "assembly/AssemblyDocument.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/Theme.h"

#include <AIS_Shape.hxx>

#include <QCoreApplication>
#include <QHeaderView>
#include <QLabel>
#include <QProgressDialog>
#include <QPushButton>
#include <QTreeWidget>

namespace bl::ui {

void InterferenceCommand::start() {
    DocumentView* view = m_host.activeView();
    if (!view || !view->assembly()) {
        return;
    }
    m_components = view->selectedBodies();
    if (m_components.size() < 2) {
        m_components.clear();
    }
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(m_components.isEmpty()
                         ? tr("Every component shown is compared with the others. To compare only some of them, "
                              "select them first.")
                         : tr("Comparing the %n component(s) selected.", nullptr, static_cast<int>(m_components.size())));
    PanelGroup* group = panel.addGroup(tr("Results"));
    m_summary = group->addText();
    m_summary->setWordWrap(true);
    m_list = new QTreeWidget;
    m_list->setObjectName(QStringLiteral("InterferenceList"));
    m_list->setHeaderLabels({tr("Components"), tr("Volume")});
    m_list->setRootIsDecorated(false);
    m_list->setMinimumHeight(220);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setStretchLastSection(false);
    group->addRow(QString(), m_list);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &InterferenceCommand::show);
    auto* again = new QPushButton(tr("Calculate Again"));
    group->addRow(QString(), again);
    connect(again, &QPushButton::clicked, this, &InterferenceCommand::calculate);
    calculate();
}

void InterferenceCommand::unitsChanged() {
    // The components may have moved: the results are no longer those of what is shown.
    if (m_list) {
        m_result = {};
        list();
        m_summary->setText(tr("The assembly changed: calculate again."));
        show();
    }
}

void InterferenceCommand::calculate() {
    DocumentView* view = m_host.activeView();
    if (!view || !view->assembly()) {
        return;
    }
    QProgressDialog progress(tr("Comparing components…"), tr("Cancel"), 0, 0, view->window());
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(700);
    m_result = assembly::findInterferences(view->assembly()->model(), m_components, [&progress](int done, int total) {
        progress.setMaximum(total);
        progress.setValue(done);
        return !progress.wasCanceled();
    });
    progress.reset();
    list();
    show();
}

void InterferenceCommand::list() {
    const DocumentView* view = m_host.activeView();
    const assembly::AssemblyModel& model = view->assembly()->model();
    m_list->clear();
    for (const assembly::Interference& i : m_result.found) {
        const assembly::Component* a = model.component(i.first);
        const assembly::Component* b = model.component(i.second);
        auto* item = new QTreeWidgetItem(m_list);
        const QString names = tr("%1, %2").arg(a ? a->name : QString(), b ? b->name : QString());
        item->setText(0, names);
        item->setToolTip(0, names);
        item->setText(1, QString::fromStdString(units::formatVolume(i.volume, m_host.units())));
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    }
    QString text = m_result.found.empty() ? tr("No interference: %n pair(s) near each other, none overlap.", nullptr, m_result.pairs)
                                          : tr("%n pair(s) of components overlap, shown in red.", nullptr,
                                               static_cast<int>(m_result.found.size()));
    if (m_result.failed) {
        text += QLatin1Char(' ') + tr("%n pair(s) could not be compared.", nullptr, m_result.failed);
    }
    if (m_result.cancelled) {
        text = tr("Cancelled before every pair was compared.") + QLatin1Char(' ') + text;
    }
    m_summary->setText(text);
}

void InterferenceCommand::show() {
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    render::OcctViewer* viewer = view->viewer();
    viewer->clearTemporary();
    const QList<QTreeWidgetItem*> picked = m_list->selectedItems();
    for (size_t k = 0; k < m_result.found.size(); ++k) {
        if (!picked.isEmpty() && !picked.contains(m_list->topLevelItem(static_cast<int>(k)))) {
            continue;
        }
        Handle(AIS_Shape) red = new AIS_Shape(m_result.found[k].shape);
        red->SetColor(colorBlindSafe() ? Quantity_Color(0.835, 0.369, 0.0, Quantity_TOC_sRGB) : Quantity_Color(0.85, 0.10, 0.10, Quantity_TOC_sRGB));
        viewer->showTemporary(red);
        viewer->context()->SetDisplayMode(red, AIS_Shaded, false);
    }
    viewer->redraw();
}

} // namespace bl::ui
