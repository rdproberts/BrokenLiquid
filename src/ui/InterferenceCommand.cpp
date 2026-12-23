#include "ui/InterferenceCommand.h"

#include "assembly/AssemblyDocument.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/Theme.h"

#include <AIS_Shape.hxx>

#include <QCheckBox>
#include <QCoreApplication>
#include <QHeaderView>
#include <QLabel>
#include <QProgressDialog>
#include <QPushButton>
#include <QTreeWidget>

#include <algorithm>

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
    m_threaded = new QCheckBox(tr("Include threaded fits"));
    m_threaded->setToolTip(tr("A screw in a tapped hole shares the volume of its thread with it. Such fits are left out unless "
                              "this is on."));
    group->addRow(QString(), m_threaded);
    connect(m_threaded, &QCheckBox::toggled, this, [this] {
        list();
        show();
    });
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
    m_shown = m_result.found;
    if (m_threaded->isChecked()) {
        m_shown.insert(m_shown.end(), m_result.threaded.begin(), m_result.threaded.end());
        std::stable_sort(m_shown.begin(), m_shown.end(),
                         [](const assembly::Interference& a, const assembly::Interference& b) { return a.volume > b.volume; });
    }
    for (const assembly::Interference& i : m_shown) {
        const assembly::Component* a = model.component(i.first);
        const assembly::Component* b = model.component(i.second);
        auto* item = new QTreeWidgetItem(m_list);
        const bool inside = i.first == i.second; // two parts of one sub-assembly
        const auto name = [](const assembly::Component* c, const QString& part) {
            return (c ? c->name : QString()) + (part.isEmpty() ? QString() : QLatin1Char('/') + part);
        };
        const QString names = inside ? tr("%1, %2").arg(name(a, i.inside.first), i.inside.second)
                                     : tr("%1, %2").arg(name(a, i.inside.first), name(b, i.inside.second));
        item->setText(0, names);
        item->setToolTip(0, names);
        item->setText(1, QString::fromStdString(units::formatVolume(i.volume, m_host.units())));
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    }
    QString text = m_shown.empty() ? tr("No interference: %n pair(s) near each other, none overlap.", nullptr, m_result.pairs)
                                   : tr("%n pair(s) of components overlap, shown in red.", nullptr, static_cast<int>(m_shown.size()));
    if (!m_result.threaded.empty()) {
        text += QLatin1Char(' ') + (m_threaded->isChecked()
                                        ? tr("%n of them are threaded fits (screws in tapped holes).", nullptr,
                                             static_cast<int>(m_result.threaded.size()))
                                        : tr("%n threaded fit(s) (screws in tapped holes) left out.", nullptr,
                                             static_cast<int>(m_result.threaded.size())));
    }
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
    for (size_t k = 0; k < m_shown.size(); ++k) {
        if (!picked.isEmpty() && !picked.contains(m_list->topLevelItem(static_cast<int>(k)))) {
            continue;
        }
        Handle(AIS_Shape) red = new AIS_Shape(m_shown[k].shape);
        red->SetColor(colorBlindSafe() ? Quantity_Color(0.835, 0.369, 0.0, Quantity_TOC_sRGB) : Quantity_Color(0.85, 0.10, 0.10, Quantity_TOC_sRGB));
        viewer->showTemporary(red);
        viewer->context()->SetDisplayMode(red, AIS_Shaded, false);
    }
    viewer->redraw();
}

} // namespace bl::ui
