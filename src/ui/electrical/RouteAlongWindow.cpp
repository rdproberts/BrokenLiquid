#include "doc/Document.h"
#include "doc/RoutePlan.h"
#include "route/Path.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/electrical/RouteStrokes.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bl::ui {
void MainWindow::routeAlongPaths() {
    const auto title = tr("Route Along Paths (Preview)");
    const auto id = chooseRoute(title);
    if (id.isNull())
        return;
    auto* part = activeDocument();
    const auto& model = part->model();
    const auto source = model.feature(id)->route;
    doc::PreparedPaths plan;
    if (source->prepared)
        plan = *source->prepared;
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* form = new QVBoxLayout(&dialog);
    form->addWidget(
        new QLabel(tr("Choose a clip or type X Y Z in mm at each end. Joined stretches form a path.")));
    auto table = [&](QStringList headings) {
        auto* t = new QTableWidget(0, headings.size());
        t->setHorizontalHeaderLabels(headings);
        t->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        t->verticalHeader()->hide();
        t->setSelectionBehavior(QAbstractItemView::SelectRows);
        t->setSelectionMode(QAbstractItemView::SingleSelection);
        t->setMinimumHeight(130);
        form->addWidget(t);
        return t;
    };
    auto* paths =
        table({tr("Stretch"), tr("From"), tr("To"), tr("Limit (mm)"), tr("Use"), tr("Bundle (mm)")});
    auto* tools = new QHBoxLayout;
    form->addLayout(tools);
    auto* add = new QPushButton(tr("Add Stretch"));
    auto* remove = new QPushButton(tr("Remove"));
    auto* sketch = new QComboBox;
    auto* lines = new QPushButton(tr("Add Sketch Lines"));
    for (auto& s : model.sketches)
        sketch->addItem(s.name, s.id);
    lines->setEnabled(sketch->count() > 0);
    tools->addWidget(add);
    tools->addWidget(remove);
    tools->addStretch();
    tools->addWidget(sketch);
    tools->addWidget(lines);
    auto* wires = table({tr("Route wire"), tr("Use"), tr("Length (mm)"), tr("Cut (mm)")});
    auto* prefs = new QHBoxLayout;
    form->addLayout(prefs);
    auto* manual = new QCheckBox(tr("Replace hand routes"));
    prefs->addWidget(manual);
    auto number = [&](QString label, double low, double value) {
        auto* field = new QDoubleSpinBox;
        field->setRange(low, 1e6);
        field->setValue(value);
        prefs->addWidget(new QLabel(label));
        prefs->addWidget(field);
        return field;
    };
    auto* penalty = number(tr("Cost off path"), 1, plan.penalty);
    auto* reach = number(tr("Max approach (mm)"), -1, plan.reach.value_or(-1));
    reach->setSpecialValueText(tr("Any"));
    auto* slack = number(tr("Slack (%)"), 0, 3);
    auto* note = new QLabel;
    note->setWordWrap(true);
    form->addWidget(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* preview = buttons->addButton(tr("Preview"), QDialogButtonBox::ActionRole);
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    form->addWidget(buttons);
    auto* viewer = m_activeView->viewer();
    const auto cleanup = qScopeGuard([viewer = QPointer(viewer)] {
        if (viewer)
            viewer->clearTemporary();
    });
    doc::Routing result;
    auto invalidate = [&] {
        note->clear();
        if (!ok->isEnabled())
            return;
        ok->setEnabled(false);
        viewer->clearTemporary();
        for (auto* t : {paths, wires}) {
            const QSignalBlocker quiet(t);
            for (int i = 0; i < t->rowCount(); ++i)
                for (int j = t == paths ? 5 : 2; j < t->columnCount(); ++j)
                    if (auto* cell = t->item(i, j))
                        cell->setText({});
        }
    };
    invalidate();
    for (auto* t : {paths, wires})
        connect(t, &QTableWidget::itemChanged, &dialog, invalidate);
    for (auto* field : {penalty, reach, slack})
        connect(field, &QDoubleSpinBox::valueChanged, &dialog, invalidate);
    connect(manual, &QCheckBox::toggled, &dialog, invalidate);
    auto rule = [&](route::Use use) {
        auto* combo = new QComboBox;
        combo->addItems({tr("Normal"), tr("Preferred"), tr("Forbidden"), tr("Locked")});
        combo->setCurrentIndex(int(use));
        connect(combo, &QComboBox::currentIndexChanged, &dialog, invalidate);
        return combo;
    };
    auto fixed = [](const QString& text) {
        auto* cell = new QTableWidgetItem(text);
        cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
        return cell;
    };
    for (auto& wire : source->wires) {
        int row = wires->rowCount();
        wires->insertRow(row);
        auto* item = fixed(tr("%1   %2").arg(row + 1).arg(doc::wireNumber(*source, wire)));
        item->setCheckState(Qt::Checked);
        wires->setItem(row, 0, item);
        wires->setCellWidget(row, 1, rule(plan.rules.value(wire.id)));
    }
    auto append = [&](doc::PreparedStretch s) {
        invalidate();
        int i = paths->rowCount();
        paths->insertRow(i);
        auto* name = new QTableWidgetItem(s.name);
        name->setData(Qt::UserRole, s.sketch);
        name->setData(Qt::UserRole + 1, s.line);
        paths->setItem(i, 0, name);
        if (!s.sketch.isNull()) {
            auto* original = model.sketch(s.sketch);
            paths->setItem(i, 1, fixed(original ? original->name : tr("Missing sketch")));
            paths->setItem(i, 2, fixed(tr("Line %1").arg(s.line)));
        } else {
            const auto shortest = [](double v) { return QString::number(v, 'g', QLocale::FloatingPointShortest); };
            auto end = [&](doc::PathEnd e) {
                auto* combo = new QComboBox;
                combo->setEditable(true);
                combo->setInsertPolicy(QComboBox::NoInsert);
                for (auto& c : model.connections)
                    if (c.kind == doc::ConnectionKind::Clip) {
                        auto* f = model.feature(c.id);
                        combo->addItem(f ? f->name : c.id.toString(), c.id);
                    }
                if (!e.clip.isNull() && combo->findData(e.clip) < 0)
                    combo->addItem(tr("Missing clip"), e.clip);
                combo->setCurrentIndex(combo->findData(e.clip));
                if (e.clip.isNull())
                    combo->setEditText(QStringList{shortest(e.at.X()), shortest(e.at.Y()), shortest(e.at.Z())}.join(' '));
                connect(combo, &QComboBox::currentTextChanged, &dialog, invalidate);
                return combo;
            };
            paths->setCellWidget(i, 1, end(s.from));
            paths->setCellWidget(i, 2, end(s.to));
        }
        paths->setItem(i, 3, new QTableWidgetItem(QString::number(s.diameter, 'g', 15)));
        paths->setCellWidget(i, 4, rule(s.use));
    };
    for (auto& s : plan.paths)
        append(s);
    connect(add, &QPushButton::clicked, &dialog, [&] {
        doc::PreparedStretch s;
        int serial = paths->rowCount();
        do
            s.name = tr("Path %1").arg(++serial);
        while (!paths->findItems(s.name, Qt::MatchExactly).isEmpty());
        s.diameter = 10;
        append(s);
        paths->setCurrentCell(paths->rowCount() - 1, 1);
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        invalidate();
        paths->removeRow(paths->currentRow());
    });
    connect(lines, &QPushButton::clicked, &dialog, [&] {
        auto* s = model.sketch(sketch->currentData().toUuid());
        if (!s)
            return;
        for (auto& c : s->sketch.curves())
            if (c.type == sketch::CurveType::Line) {
                doc::PreparedStretch stretch;
                stretch.name = s->name + "/" + QString::number(c.id);
                stretch.sketch = s->id;
                stretch.line = c.id;
                stretch.diameter = 10;
                append(stretch);
            }
    });
    auto readEnd = [&](int i, int col) -> doc::PathEnd {
        auto* box = qobject_cast<QComboBox*>(paths->cellWidget(i, col));
        auto text = box->currentText().simplified();
        int at = box->findText(text);
        if (at >= 0)
            return {{}, box->itemData(at).toUuid()};
        auto fields = text.split(' ');
        double xyz[3];
        for (int axis = 0; axis < 3; ++axis) {
            bool valid;
            xyz[axis] = fields.value(axis).toDouble(&valid);
            if (fields.size() != 3 || !valid)
                throw std::invalid_argument(
                    tr("Choose a clip or enter X Y Z on row %1.").arg(i + 1).toStdString());
        }
        return {{xyz[0], xyz[1], xyz[2]}, {}};
    };
    connect(preview, &QPushButton::clicked, &dialog, [&] {
        invalidate();
        try {
            const QSignalBlocker quiet(paths), quietWires(wires);
            plan.paths.clear();
            plan.penalty = penalty->value();
            plan.reach.reset();
            if (reach->value() >= 0)
                plan.reach = reach->value();
            for (int i = 0; i < paths->rowCount(); ++i) {
                auto& s = plan.paths.emplace_back();
                auto* name = paths->item(i, 0);
                s.name = name->text();
                s.sketch = name->data(Qt::UserRole).toUuid();
                s.line = name->data(Qt::UserRole + 1).toInt();
                if (s.sketch.isNull()) {
                    s.from = readEnd(i, 1);
                    s.to = readEnd(i, 2);
                }
                s.diameter = paths->item(i, 3)->text().toDouble();
                s.use = route::Use(qobject_cast<QComboBox*>(paths->cellWidget(i, 4))->currentIndex());
            }
            QSet<QUuid> selected;
            for (int i = 0; i < wires->rowCount(); ++i) {
                auto wire = source->wires[i].id;
                if (wires->item(i, 0)->checkState() == Qt::Checked)
                    selected.insert(wire);
                plan.rules[wire] =
                    route::Use(qobject_cast<QComboBox*>(wires->cellWidget(i, 1))->currentIndex());
            }
            result = doc::planRoutes(model, id, plan, slack->value(), selected, manual->isChecked());
            auto mm = [&](double d) { return fixed(QString::number(d, 'f', 2)); };
            for (int i = 0; i < paths->rowCount(); ++i)
                paths->setItem(i, 5, mm(result.fill.value(plan.paths[i].name)));
            for (int i = 0; i < wires->rowCount(); ++i) {
                auto cut = result.lengths.value(source->wires[i].id);
                wires->setItem(i, 2, mm(cut.length));
                wires->setItem(i, 3, mm(cut.cutLength));
            }
            if (viewer->isGlReady()) {
                Handle(RouteStrokes) draw = new RouteStrokes;
                auto& stroke = draw->strokes.emplace_back(QColor(57, 206, 248), 3.f);
                auto p = [](const route::Vector& v) { return gp_Pnt(v.x(), v.y(), v.z()); };
                for (auto& path : result.built->paths) {
                    auto points = path->polyline(std::max(.01, viewer->pixelSize() * .35));
                    for (size_t i = 1; i < points.size(); ++i)
                        stroke.line(p(points[i - 1]), p(points[i]));
                }
                viewer->showTemporary(draw, false);
            }
            note->setText(result.notes.isEmpty()
                              ? tr("Preview ready.")
                              : result.notes.first() + tr(" (%1 notes)").arg(result.notes.size()));
            note->setToolTip(result.notes.join('\n'));
            ok->setEnabled(true);
        } catch (const std::exception& e) {
            note->setText(QString::fromUtf8(e.what()));
        }
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(860, 550);
    if (dialog.exec() == QDialog::Accepted && ok->isEnabled()) {
        try {
            doc::applyRoutes(*part, id, std::move(result));
        } catch (const std::exception& e) {
            QMessageBox::warning(this, title, QString::fromUtf8(e.what()));
        }
    }
}
} // namespace bl::ui
