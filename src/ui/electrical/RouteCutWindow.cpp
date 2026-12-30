#include "doc/Route.h"
#include "electrical/WiringDocument.h"
#include "ui/CommandRegistry.h"
#include "ui/FeatureTreePanel.h"
#include "ui/MainWindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace bl::ui {
using electrical::WiringDocument;

void MainWindow::registerRouteCuts() {
    m_registry->add(
        {"route.cuts", tr("Wire Cut Lengths…"), tr("Set allowances, slack and bend checks"), "pipe"},
        [this] { editRouteCuts(); });
}

void MainWindow::updateRouteCuts() {
    const auto* part = activeDocument();
    const bool offer =
        (activeView() && qobject_cast<WiringDocument*>(activeView()->base())) ||
        (part && std::ranges::any_of(part->model().features, [](const auto& f) { return bool(f.routed); }));
    auto* a = m_registry->action("route.cuts");
    const bool changed = a->isVisible() != offer;
    a->setVisible(offer);
    a->setEnabled(offer && !m_command);
    if (changed && m_search)
        refreshCommandSearch();
}

void MainWindow::editRouteCuts() {
    if (!activeView())
        return;
    auto* project = qobject_cast<WiringDocument*>(activeView()->base());
    auto* part = activeDocument();
    if (!project && !part)
        return;
    const auto units = activeView()->base()->units();
    const auto factor = units::lengthFactor(units.system);
    const auto symbol = QString::fromLatin1(units::lengthSymbol(units.system));
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Wire Cut Lengths (Preview)"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* source = new QComboBox(&dialog);
    doc::RouteDefaults defaults;
    if (part && part->model().routeDefaults)
        defaults = *part->model().routeDefaults;
    if (part) {
        auto* top = new QFormLayout;
        layout->addLayout(top);
        top->addRow(tr("Project defaults"), source);
        source->addItem(defaults.project.isNull() ? tr("No project") : tr("Keep saved snapshot"));
        for (auto* v : views()) {
            if (auto* d = qobject_cast<WiringDocument*>(v->base())) {
                auto label = d->title();
                if (defaults.project == d->project().id) {
                    const bool current = defaults.snapshot == d->project().cuts;
                    source->setItemText(0, current ? tr("%1 (current)").arg(label)
                                                   : tr("%1 (out of date)").arg(label));
                    label = tr("Refresh from %1").arg(label);
                }
                source->addItem(label, QVariant::fromValue(d));
            }
        }
        source->addItem(tr("Clear project settings"));
    } else
        source->hide();

    struct Row {
        QUuid feature, wire;
        route::CutOptions options, saved;
    };
    std::vector<Row> rows{{{}, {}, project ? project->project().cuts : defaults.harness, {}}};
    rows.front().saved = rows.front().options;
    auto* table = new QTableWidget(1, 10);
    layout->addWidget(table);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setHorizontalHeaderLabels({tr("Scope"), tr("Wire"), tr("Curve"), tr("Start"), tr("End"),
                                      tr("Slack"), tr("Step"), tr("Cut"), tr("Tightest"), tr("Required")});
    const auto cell = [&](int row, int col, const QString& value) {
        table->setItem(row, col, new QTableWidgetItem(value));
    };
    cell(0, 0, project ? tr("Project") : tr("Harness"));
    int selected = 0;
    const auto length = [&](double mm) { return QString::fromStdString(units::formatLength(mm, units)); };
    if (part) {
        for (const auto& f : part->model().features) {
            if (!f.routed)
                continue;
            if (f.id == m_tree->selectedFeature())
                selected = table->rowCount();
            for (const auto& w : f.route->wires) {
                const int i = table->rowCount();
                table->insertRow(i);
                const auto c = f.routed->cuts.value(w.id);
                rows.push_back({f.id, w.id, w.cut, w.cut});
                cell(i, 0, f.name);
                cell(i, 1, w.name);
                cell(i, 2, length(c.length));
                cell(i, 3, length(c.settings.start));
                cell(i, 4, length(c.settings.end));
                cell(i, 5, tr("%1%").arg(c.settings.slack));
                cell(i, 6, length(c.settings.step));
                cell(i, 7, length(c.cutLength));
                cell(i, 8, std::isfinite(c.tightest) ? length(c.tightest) : tr("Straight"));
                cell(i, 9,
                     (c.settings.moving ? tr("Moving ") : tr("Fixed ")) +
                         (c.required ? length(c.required) : tr("unknown")));
                if (c.tight)
                    table->item(i, 8)->setForeground(QColor(235, 80, 45));
            }
        }
    }
    const auto& base = rows.front().options;
    route::Cut inherited;
    inherited.apply(defaults.snapshot);
    inherited.apply(base);
    cell(0, 3, base.start || defaults.snapshot.start ? length(inherited.start) : tr("At pin"));
    cell(0, 4, base.end || defaults.snapshot.end ? length(inherited.end) : tr("At pin"));
    cell(0, 5, tr("%1%").arg(inherited.slack));
    cell(0, 6, length(inherited.step));
    cell(0, 9, inherited.moving ? tr("Moving") : tr("Fixed"));
    table->resizeColumnsToContents();
    table->verticalHeader()->hide();
    if (project)
        table->setFixedHeight(table->horizontalHeader()->height() + table->rowHeight(0) + 30);
    auto* note =
        new QLabel(tr("Tick a box to override the inherited value of the selected row. Changed rows turn bold. Both ends are added "
                      "before slack, then each cut rounds up. The initial 2% for handling and 1 mm step "
                      "are estimates. Check the pin allowances and bend data before cutting."));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* form = new QFormLayout;
    layout->addLayout(form);
    QCheckBox* checks[4];
    QDoubleSpinBox* sizes[4];
    const QString labels[] = {tr("Start allowance"), tr("End allowance"), tr("Slack"), tr("Round up to")};
    for (int i = 0; i < 4; ++i) {
        checks[i] = new QCheckBox(labels[i]);
        auto* size = sizes[i] = new QDoubleSpinBox;
        size->setDecimals(4);
        size->setRange(0, 1e7);
        size->setSuffix(i == 2 ? tr(" %") : " " + symbol);
        form->addRow(checks[i], size);
        connect(checks[i], &QCheckBox::toggled, size, &QDoubleSpinBox::setEnabled);
    }
    auto* mode = new QComboBox;
    mode->addItems({tr("Inherit"), tr("Fixed"), tr("Moving")});
    form->addRow(tr("Bend check"), mode);
    const auto gain = [&](int i) { return i == 2 ? 1. : factor; };
    // What the fields say belongs to the row they were filled from.
    const auto take = [&](int row) {
        if (row < 0)
            return;
        route::CutOptions o;
        std::optional<double>* fields[] = {&o.start, &o.end, &o.slack, &o.step};
        const std::optional<double> before[] = {rows[row].options.start, rows[row].options.end, rows[row].options.slack,
                                                rows[row].options.step};
        for (int i = 0; i < 4; ++i) {
            if (!checks[i]->isChecked())
                continue;
            *fields[i] = sizes[i]->value() * gain(i);
            // The field rounds: an untouched value stays as it was.
            if (before[i] && std::abs(*before[i] - **fields[i]) < 6e-5 * gain(i))
                *fields[i] = before[i];
        }
        if (mode->currentIndex())
            o.moving = mode->currentIndex() == 2;
        rows[row].options = o;
        for (int i = 0; i < 2; ++i)
            if (auto* item = table->item(row, i)) {
                auto font = item->font();
                font.setBold(o != rows[row].saved);
                item->setFont(font);
            }
    };
    connect(table, &QTableWidget::currentCellChanged, &dialog, [&](int row, int, int from) {
        if (row == from)
            return;
        take(from);
        if (row < 0)
            return;
        const auto& r = rows[row];
        const auto& o = r.options;
        const auto c =
            row ? part->model().feature(r.feature)->routed->cuts.value(r.wire).settings : inherited;
        const bool set[] = {bool(o.start), bool(o.end), bool(o.slack), bool(o.step)};
        const double values[] = {o.start.value_or(c.start), o.end.value_or(c.end), o.slack.value_or(c.slack),
                                 o.step.value_or(c.step)};
        for (int i = 0; i < 4; ++i) {
            checks[i]->setChecked(set[i]);
            sizes[i]->setEnabled(set[i]);
            sizes[i]->setValue(values[i] / gain(i));
        }
        mode->setCurrentIndex(o.moving ? (*o.moving ? 2 : 1) : 0);
    });
    table->setCurrentCell(selected, 0);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(920, project ? 360 : 510);
    while (dialog.exec() == QDialog::Accepted) {
        take(table->currentRow());
        try {
            for (const auto& row : rows)
                route::Cut{}.apply(row.options);
            if (project) {
                project->transact(tr("Wire cut defaults"), [&](electrical::Project& p) {
                    p.cuts = rows.front().options;
                    return true;
                });
            } else {
                defaults.harness = rows.front().options;
                if (source->currentIndex()) {
                    auto* d = source->currentData().value<WiringDocument*>();
                    defaults.project = d ? d->project().id : QUuid{};
                    defaults.snapshot = d ? d->project().cuts : route::CutOptions{};
                }
                std::vector<doc::WireCutEdit> edits;
                for (const auto& row : rows)
                    if (!row.wire.isNull() && row.options != row.saved)
                        edits.push_back({row.feature, row.wire, row.options});
                doc::setRouteCuts(*part, defaults, edits);
            }
            return;
        } catch (const std::exception& e) {
            QMessageBox::warning(this, dialog.windowTitle(), QString::fromUtf8(e.what()));
        }
    }
}
} // namespace bl::ui
