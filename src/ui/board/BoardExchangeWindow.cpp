#include "ui/MainWindow.h"

#include "board/BoardExchange.h"
#include "doc/EdgeProjection.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/FeatureTreePanel.h"
#include "ui/board/BoardAreas.h"

#include <TopoDS.hxx>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using Area = doc::BoardShape::Area;

bool confirm(QDialog& dialog, QFormLayout& form) {
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form.addRow(buttons);
    return dialog.exec() == QDialog::Accepted;
}

QDoubleSpinBox* distance(double minimum = -1e6) {
    auto* field = new QDoubleSpinBox;
    field->setDecimals(6);
    field->setRange(minimum, 1e6);
    field->setSuffix(MainWindow::tr(" mm"));
    return field;
}

void areas(QWidget* parent, doc::Document& part, const QUuid& id, const QUuid& selected) {
    const auto& model = part.model();
    const auto board = model.feature(id)->board;
    auto edits = board->areas;
    QDialog dialog(parent);
    dialog.setWindowTitle(MainWindow::tr("Board Keep-outs"));
    QFormLayout form(&dialog);
    auto* shown = new QCheckBox(MainWindow::tr("Show areas in 3D"));
    shown->setChecked(board->showAreas);
    form.addRow(shown);
    auto* list = new QListWidget;
    form.addRow(list);
    auto* remove = new QPushButton(MainWindow::tr("Remove local area"));
    form.addRow(remove);
    auto* sketch = new QComboBox;
    for (const auto& s : model.sketches) {
        sketch->addItem(s.name, s.id);
        if (s.id == selected) sketch->setCurrentIndex(sketch->count() - 1);
    }
    if (!sketch->count()) sketch->addItem(MainWindow::tr("Draw a closed sketch on the board first"));
    form.addRow(MainWindow::tr("Sketch"), sketch);
    const QStringList kinds{MainWindow::tr("No parts"), MainWindow::tr("No copper"),
                            MainWindow::tr("No holes"), MainWindow::tr("Maximum part height")};
    auto* kind = new QComboBox;
    kind->addItems(kinds);
    auto* side = new QComboBox;
    side->addItems({MainWindow::tr("Top"), MainWindow::tr("Bottom"), MainWindow::tr("Both sides")});
    auto* height = distance(0);
    height->setSpecialValueText(MainWindow::tr("Enter a height"));
    height->setEnabled(false);
    form.addRow(MainWindow::tr("Limit"), kind);
    form.addRow(MainWindow::tr("Side"), side);
    form.addRow(MainWindow::tr("Height"), height);
    auto* add = new QPushButton(MainWindow::tr("Add area"));
    add->setEnabled(!model.sketches.empty());
    form.addRow(add);
    const auto refresh = [&] {
        list->clear();
        for (const auto& a : edits) {
            const auto* s = model.sketch(a.sketch);
            const auto name = a.sketch.isNull() ? MainWindow::tr("From board") :
                              s ? s->name : MainWindow::tr("Missing sketch");
            auto description = kinds[a.height ? 3 : int(a.kind)];
            if (a.height) description += MainWindow::tr(" %1 mm").arg(planar::toMm(*a.height));
            list->addItem(QStringLiteral("%1   %2   %3").arg(name, side->itemText(a.both ? 2 : int(a.bottom)), description));
        }
        list->setCurrentRow(list->count() - 1);
    };
    remove->setEnabled(false);
    QObject::connect(list, &QListWidget::currentRowChanged, &dialog, [&](int i) {
        remove->setEnabled(i >= 0 && i < int(edits.size()) && !edits[i].sketch.isNull());
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        edits.erase(edits.begin() + list->currentRow());
        refresh();
    });
    QObject::connect(kind, &QComboBox::currentIndexChanged, &dialog, [&](int i) {
        height->setEnabled(i == 3);
        side->setEnabled(i != 2);
        if (i == 2) side->setCurrentIndex(2);
    });
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        if (kind->currentIndex() == 3 && height->value() <= 0) {
            height->setFocus();
            height->selectAll();
            return;
        }
        auto& area = edits.emplace_back();
        area.sketch = sketch->currentData().toUuid();
        area.bottom = side->currentIndex() == 1;
        area.both = side->currentIndex() == 2;
        if (kind->currentIndex() == 3) area.height = planar::fromMm(height->value());
        else area.kind = Area::Kind(kind->currentIndex());
        refresh();
    });
    refresh();
    if (confirm(dialog, form) && (edits != board->areas || shown->isChecked() != board->showAreas))
        board::editAreas(part, id, std::move(edits), shown->isChecked());
}

} // namespace

void MainWindow::boardExchange(const QString& action) {
    auto* part = activeDocument();
    if (!part) return;
    const auto& model = part->model();
    const auto selected = m_tree->selectedSketch();
    const auto feature = m_tree->selectedFeature();
    const bool outline = action == "outline";
    QDialog dialog(this);
    dialog.setWindowTitle(m_registry->action("board." + action)->text());
    QFormLayout form(&dialog);
    auto* source = new QComboBox;
    form.addRow(tr("Source"), source);
    for (const auto& f : model.features) {
        if (!f.board) continue;
        source->addItem(model.featureName(f), f.id);
        if (feature == f.id) source->setCurrentIndex(source->count() - 1);
    }
    TopoDS_Face face;
    board::OutlineOptions options;
    std::vector<QLineEdit*> names;
    auto* thou = new QCheckBox(tr("Thousandths of an inch"), &dialog);
    auto* x = outline ? distance() : nullptr;
    auto* y = outline ? distance() : nullptr;
    if (outline) {
        thou->hide();
        for (const auto& s : model.sketches) {
            source->addItem(s.name, s.id);
            if (selected == s.id) source->setCurrentIndex(source->count() - 1);
        }
        if (m_activeView && m_activeView->viewer()) {
            for (const auto& pick : m_activeView->viewer()->selection()) {
                if (pick.shape.IsNull() || pick.shape.ShapeType() != TopAbs_FACE) continue;
                face = TopoDS::Face(pick.shape);
                source->addItem(tr("Selected face"));
                source->setCurrentIndex(source->count() - 1);
                break;
            }
        }
        form.addRow(tr("Origin X"), x);
        form.addRow(tr("Origin Y"), y);
        const QStringList labels{tr("Outline layer"), tr("Cut-outs layer"), tr("Holes layer"), tr("Keep-outs layer")};
        for (int i = 0; i < labels.size(); ++i) {
            names.push_back(new QLineEdit(options.layers[i]));
            form.addRow(labels[i], names.back());
        }
    } else {
        if (action == "idf") form.addRow(thou);
        else thou->hide();
    }
    if (!source->count()) {
        showStatus(tr("Select a flat face, draw a closed sketch or insert a board first."));
        return;
    }
    if ((action != "areas" || source->count() > 1) && !confirm(dialog, form)) return;
    const auto id = source->currentData().toUuid();
    try {
        if (action == "areas") {
            areas(this, *part, id, selected);
            return;
        }
        if (outline) {
            const auto* sketch = model.sketch(id);
            options.origin = {planar::fromMm(x->value()), planar::fromMm(y->value())};
            for (int i = 0; i < options.layers.size(); ++i) options.layers[i] = names[i]->text();
            const auto path = QFileDialog::getSaveFileName(this, tr("Export Board Outline"), {}, tr("DXF (*.dxf)"));
            if (path.isEmpty()) return;
            const auto dxf = id.isNull() ? board::outlineDxf(doc::outlineOf(face), options) :
                              sketch ? board::outlineDxf(sketch->sketch, options) :
                                       board::outlineDxf(board::resolvedBoard(model, id), options);
            board::saveOutline(dxf, path);
        } else {
            const auto path = QFileDialog::getSaveFileName(this, tr("Export Board as IDF"), {}, tr("IDF (*.emn)"));
            if (path.isEmpty()) return;
            const auto library = board::pairedLibrary(path);
            if (QFileInfo::exists(library) && QMessageBox::question(this, tr("Export Board as IDF"),
                    tr("Replace the existing library %1?").arg(library)) != QMessageBox::Yes) return;
            board::exportIdf(board::resolvedBoard(model, id), path, thou->isChecked());
        }
        showStatus(tr("Board exported."));
    } catch (const std::exception& e) {
        QMessageBox::warning(this, dialog.windowTitle(), QString::fromUtf8(e.what()));
    }
}

void MainWindow::runBoardAreasDemo() {
    auto* part = newPart();
    auto snapshot = board::fromFile("tests/electrical/data/trial.emn");
    const auto id = board::applyBoard(*part, snapshot);
    doc::SketchFeature sketch;
    sketch.sketch.addCircle(15, 14, 3);
    sketch.visible = false;
    part->transact(tr("Area sketch"), [&](doc::PartModel& m) {
        sketch.name = tr("Sketch%1").arg(++m.sketchCount);
        m.sketches.push_back(sketch);
        auto& entry = m.features.emplace_back();
        entry.type = doc::FeatureType::Sketch;
        entry.id = sketch.id;
        return true;
    });
    auto edits = snapshot->areas;
    auto& area = edits.emplace_back();
    area.sketch = sketch.id;
    area.height = planar::fromMm(6);
    board::editAreas(*part, id, edits, true);
    m_registry->trigger("view.fit");
    spdlog::info("demo board-keep-outs: {} parts, {} areas, {} blocks", snapshot->placements.size(),
                 edits.size(), boardAreaBlocks(part->model(), false).size());
}

} // namespace bl::ui
