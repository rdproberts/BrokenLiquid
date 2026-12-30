#include "ui/InterferenceCommand.h"

#include "assembly/AssemblyDocument.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/Theme.h"

#include <AIS_Shape.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QInputDialog>
#include <QPointer>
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
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(m_components.isEmpty()
                         ? tr("Select components before starting to compare them against the rest.")
                         : tr("%n component(s) selected.", nullptr, static_cast<int>(m_components.size())));
    PanelGroup* settings = panel.addGroup(tr("Compare"));
    m_clearance = settings->addLength(tr("Clearance"), 0, m_host.units());
    m_clearance->setRange(0, 1e6);
    m_clearance->setToolTip(tr("Zero checks overlaps only. A positive distance includes touching parts and smaller gaps."));
    m_scope = new QComboBox;
    m_scope->addItem(tr("All visible components"));
    if (!m_components.empty()) m_scope->addItem(tr("Selection against the rest"));
    if (m_components.size() > 1) m_scope->addItem(tr("Within selection"));
    m_scope->setCurrentIndex(m_scope->count() - 1);
    if (assembly::hasHarness(view->assembly()->model())) m_scope->addItem(tr("Harnesses only"), true);
    settings->addRow(tr("Scope"), m_scope);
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
    m_ignored = new QCheckBox(tr("Show ignored"));
    group->addRow(QString(), m_ignored);
    connect(m_ignored, &QCheckBox::toggled, this, [this] {
        list();
        show();
    });
    m_list = new QTreeWidget;
    m_list->setObjectName(QStringLiteral("InterferenceList"));
    m_list->setHeaderLabels({tr("Components"), tr("Overlap / gap")});
    m_list->setRootIsDecorated(false);
    m_list->setMinimumHeight(135);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setStretchLastSection(false);
    group->addRow(QString(), m_list);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &InterferenceCommand::show);
    m_details = group->addText();
    m_details->setWordWrap(true);
    m_ignore = new QPushButton(tr("Ignore pair…"));
    group->addRow(QString(), m_ignore);
    connect(m_ignore, &QPushButton::clicked, this, &InterferenceCommand::ignorePair);
    auto* again = new QPushButton(tr("Calculate Again"));
    group->addRow(QString(), again);
    connect(again, &QPushButton::clicked, this, &InterferenceCommand::calculate);
    const auto invalidate = [this] {
        m_result = {};
        list();
        m_summary->setText(tr("Settings changed. Calculate again."));
        show();
    };
    connect(m_clearance, &LengthField::valueChanged, this, invalidate);
    connect(m_scope, &QComboBox::currentIndexChanged, this, invalidate);
    calculate();
}

void InterferenceCommand::unitsChanged() {
    // The components may have moved: the results are no longer those of what is shown.
    if (m_list) {
        m_clearance->setUnits(m_host.units());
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
    if (!m_clearance->problem().isEmpty()) {
        m_summary->setText(m_clearance->problem());
        return;
    }
    const bool harnesses = m_scope->currentData().toBool();
    const auto selected = !harnesses && m_scope->currentIndex() ? m_components : QList<QUuid>{};
    assembly::InterferenceOptions options{m_clearance->value(), m_scope->currentIndex() == 1};
    options.harnessesOnly = harnesses;
    QProgressDialog progress(tr("Comparing components…"), tr("Cancel"), 0, 0, view->window());
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(700);
    m_result = assembly::findInterferences(view->assembly()->model(), selected, [&progress](int done, int total) {
        progress.setMaximum(total);
        progress.setValue(done);
        return !progress.wasCanceled();
    }, true, options);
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
    const auto gaps = std::ranges::count_if(m_shown, [](const auto& i) { return i.gap.has_value(); });
    const int overlaps = int(m_shown.size()) - int(gaps);
    if (m_ignored->isChecked()) m_shown.insert(m_shown.end(), m_result.ignored.begin(), m_result.ignored.end());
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
        item->setToolTip(0, i.reason.isEmpty() ? names : tr("%1\nIgnored: %2").arg(names, i.reason));
        item->setText(1, i.gap ? (i.gap->distance < 1e-7 ? tr("Touching") :
                                  QString::fromStdString(units::formatLength(i.gap->distance, m_host.units())))
                               : QString::fromStdString(units::formatVolume(i.volume, m_host.units())));
        if (!i.reason.isEmpty()) {
            const auto grey = m_list->palette().brush(QPalette::Disabled, QPalette::Text);
            item->setForeground(0, grey);
            item->setForeground(1, grey);
        }
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    }
    QString text = tr("%n overlapping pair(s).", nullptr, overlaps);
    if (m_clearance->value() > 0) text += tr(" %n pair(s) below clearance.", nullptr, int(gaps));
    if (!m_result.ignored.empty()) text += tr(" %n ignored.", nullptr, int(m_result.ignored.size()));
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

void InterferenceCommand::ignorePair() {
    auto* view = m_host.activeView();
    if (!view || !view->assembly()) return;
    const int row = m_list->indexOfTopLevelItem(m_list->currentItem());
    if (row < 0 || row >= int(m_shown.size())) return;
    const auto pair = m_shown[row].key();
    const bool ignore = m_shown[row].reason.isEmpty(), overlap = !m_shown[row].gap;
    QString reason;
    if (ignore) {
        bool ok = false;
        reason = QInputDialog::getText(view, tr("Ignore pair"), tr("Why is this fit intentional?"),
                                       QLineEdit::Normal, {}, &ok).trimmed();
        if (!ok) return;
        if (reason.isEmpty()) {
            m_details->setText(tr("Give a reason before ignoring this pair."));
            return;
        }
    }
    QPointer<InterferenceCommand> guard(this);
    view->assembly()->transact(ignore ? tr("Ignore pair") : tr("Restore pair"), [&](assembly::AssemblyModel& m) {
        if (ignore) m.ignoredFits[pair] = {reason, overlap};
        else m.ignoredFits.erase(pair);
        return true;
    });
    if (guard) calculate();
}

void InterferenceCommand::show() {
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    render::OcctViewer* viewer = view->viewer();
    viewer->clearTemporary();
    const QList<QTreeWidgetItem*> picked = m_list->selectedItems();
    m_ignore->setEnabled(!picked.isEmpty());
    m_details->clear();
    for (size_t k = 0; k < m_shown.size(); ++k) {
        if (!picked.isEmpty() && !picked.contains(m_list->topLevelItem(static_cast<int>(k)))) {
            continue;
        }
        const auto& pair = m_shown[k];
        if (picked.isEmpty() && !pair.reason.isEmpty()) continue;
        if (!picked.isEmpty()) {
            m_ignore->setText(pair.reason.isEmpty() ? tr("Ignore pair…") : tr("Restore pair"));
            QStringList details;
            if (!pair.reason.isEmpty()) details << tr("Ignored: %1").arg(pair.reason);
            if (pair.gap) {
                const auto length = [&](double v) { return QString::fromStdString(units::formatLength(v, m_host.units())); };
                const auto point = [&](const gp_Pnt& p) {
                    return tr("(%1, %2, %3)").arg(length(p.X()), length(p.Y()), length(p.Z()));
                };
                details << tr("Nearest points") << point(pair.gap->first) << point(pair.gap->second);
            }
            m_details->setText(details.join(QLatin1Char('\n')));
        }
        if (pair.gap) {
            // A mark at each end: from afar the line of a narrow gap is too short to be seen.
            for (const gp_Pnt& p : {pair.gap->first, pair.gap->second}) {
                Handle(AIS_Shape) mark = new AIS_Shape(BRepBuilderAPI_MakeVertex(p).Shape());
                mark->SetColor(Quantity_NOC_ORANGE);
                viewer->showTemporary(mark);
            }
            if (pair.gap->distance >= 1e-7) {
                Handle(AIS_Shape) line = new AIS_Shape(BRepBuilderAPI_MakeEdge(pair.gap->first, pair.gap->second).Shape());
                line->SetColor(Quantity_NOC_ORANGE);
                line->SetWidth(4);
                viewer->showTemporary(line);
            }
            continue;
        }
        Handle(AIS_Shape) red = new AIS_Shape(pair.shape);
        red->SetColor(colorBlindSafe() ? Quantity_Color(0.835, 0.369, 0.0, Quantity_TOC_sRGB) : Quantity_Color(0.85, 0.10, 0.10, Quantity_TOC_sRGB));
        viewer->showTemporary(red);
        viewer->context()->SetDisplayMode(red, AIS_Shaded, false);
    }
    viewer->redraw();
}

} // namespace bl::ui
