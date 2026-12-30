#include "ui/MainWindow.h"

#include "board/GerberView.h"
#include "ui/electrical/SheetCanvas.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using board::GerberView;
using planar::Point;
using planar::toMm;
using planar::fromMm;

// A set of layers can take seconds to read and to compare.
template <class Work> auto waiting(Work work) {
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto restore = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
    return work();
}

class GerberTab final : public QWidget, private SheetOwner, private SheetTool {
    std::shared_ptr<GerberView> original, view;
    SheetCanvas* canvas;
    QListWidget* layers = new QListWidget;
    QListWidget* issues = new QListWidget;
    QSpinBox* opacity = new QSpinBox;
    QComboBox* nets = new QComboBox;
    QComboBox* measure = new QComboBox;
    QLabel* info = new QLabel;
    QLabel* length = new QLabel;
    QPushButton* back = new QPushButton(tr("End comparison"));
    std::optional<Point> start, end;

    QStringList pageNames() const override { return {tr("Artwork")}; }
    int pageIndex() const override { return 0; }
    void activatePage(int) override {}
    SheetPage page() const override { return {}; }
    BoardUnder board() override { return {&view->scene, &view->look}; }
    bool movable() const override { return false; }
    void previewMove(const QList<QUuid>&, const SheetHit&, drawing::P2) override {}
    void finishMove(const QList<QUuid>&, const SheetHit&, bool) override {}
    void nudge(const QList<QUuid>&, drawing::P2) override {}
    int wanted() const override { return Views; }

    void paintOver(QPainter& p, const SheetWindow& window) const override {
        if (!start) return;
        const auto pixel = [&](Point a) { return window.pixel({toMm(a.x), toMm(a.y)}); };
        p.setPen(QPen(QColor("#f7dc57"), 2));
        p.drawEllipse(pixel(*start), 4, 4);
        if (end) {
            p.drawLine(pixel(*start), pixel(*end));
            p.drawEllipse(pixel(*end), 4, 4);
        }
    }

    void pick(const SheetHit& hit, bool clicked) {
        const Point at{fromMm(hit.at.x), fromMm(hit.at.y)};
        const auto scale = std::abs(canvas->toPixel({1, 0}).x() - canvas->toPixel({0, 0}).x());
        const auto ids = view->hits(at, fromMm(4 / std::max(1., scale)));
        QStringList lines;
        for (const auto& id : ids.mid(0, 6)) {
            const auto item = view->items.value(id);
            lines << view->files[item.layer].name + "    " + item.description();
        }
        info->setText(lines.value(0));
        info->setToolTip(lines.join('\n'));
        if (ids.isEmpty() || !clicked) return;
        if (!measure->currentIndex()) {
            nets->setCurrentText(view->items.value(ids.front()).net);
            return;
        }
        const auto snap = view->snap(ids.front(), at, measure->currentIndex() == 2);
        if (!start || end) {
            start = snap;
            end.reset();
            length->setText(tr("Pick the second point"));
        } else {
            end = snap;
            const auto delta = *end - *start;
            length->setText(tr("%1 mm     ΔX %2     ΔY %3").arg(std::hypot(toMm(delta.x), toMm(delta.y)), 0, 'f', 4)
                                .arg(toMm(delta.x), 0, 'f', 4).arg(toMm(delta.y), 0, 'f', 4));
        }
        canvas->boardChanged();
    }

    void sheetMoved(const SheetHit& hit) override { pick(hit, false); }
    void sheetClicked(const SheetHit& hit) override { pick(hit, true); }
    void sheetLeft() override { info->clear(); }

    board::LayerLook* current() {
        const int i = layers->currentRow();
        return i < 0 || i >= view->look.layers.size() ? nullptr : &view->look.layers[i];
    }

    void refresh(int select = 0) {
        QSignalBlocker guard(layers);
        layers->clear();
        int row = 0;
        for (const auto& l : view->look.layers) {
            const auto& f = view->files[l.layer];
            auto* item = new QListWidgetItem(f.role + "   " + f.name, layers);
            item->setToolTip(f.identifiedBy + "\n" + item->text());
            item->setCheckState(l.visible ? Qt::Checked : Qt::Unchecked);
            QPixmap swatch(14, 14);
            swatch.fill(l.colour);
            item->setIcon(QIcon(swatch));
            if (select == l.layer) row = layers->count() - 1;
        }
        layers->setCurrentRow(row);
        if (auto* l = current()) {
            QSignalBlocker block(opacity);
            opacity->setValue(qRound(l->opacity * 100));
        }
        canvas->boardChanged();
    }

    void display(std::shared_ptr<GerberView> next) {
        // The canvas retains the previous scene until rebuild has switched it.
        view.swap(next);
        QSignalBlocker block(nets);
        view->look.fromBelow = original->look.fromBelow;
        back->setVisible(view != original);
        nets->setEnabled(!view->nets.isEmpty());
        issues->clear();
        issues->addItems(view->warnings);
        issues->setVisible(issues->count() > 0);
        auto names = view->nets.keys();
        names.sort();
        nets->clear();
        nets->addItem(QString());
        nets->addItems(names);
        view->light({});
        start.reset();
        end.reset();
        length->clear();
        info->clear();
        canvas->rebuild();
        refresh();
        QTimer::singleShot(0, canvas, &SheetCanvas::fit);
    }

    void compare(bool folder) {
        QStringList paths;
        if (folder) {
            const auto dir = QFileDialog::getExistingDirectory(this, tr("Compare with Folder"));
            if (dir.isEmpty()) return;
            paths << dir;
        } else {
            paths = QFileDialog::getOpenFileNames(this, tr("Compare with Files"), {},
                        tr("Gerber and drill files (%1);;All files (*)").arg(board::gerberPatterns()));
        }
        if (paths.isEmpty()) return;
        try {
            auto difference = waiting([&] { return board::compareGerber(*original, *board::openGerber(paths)); });
            if (!difference->differs()) {
                display(original);
                issues->clear();
                issues->addItems(difference->warnings);
                issues->setVisible(issues->count() > 0);
                length->setText(tr("No change in the filled areas"));
                return;
            }
            display(difference);
            length->setText(tr("Green added, red removed, grey unchanged"));
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("Compare"), QString::fromUtf8(e.what()));
        }
    }

public:
    GerberTab(std::shared_ptr<GerberView> files, QWidget* parent)
        : QWidget(parent), original(std::move(files)), view(original) {
        setProperty("gerberView", true);
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        auto* split = new QSplitter;
        outer->addWidget(split);
        canvas = new SheetCanvas(*this, split);
        connect(canvas, &SheetCanvas::paintsSlowly, info, &QLabel::setText);
        canvas->setGrid(0);
        canvas->setTool(this);
        auto* panel = new QWidget(split);
        auto* tools = new QVBoxLayout(panel);
        auto* bottom = new QCheckBox(tr("View from below"));
        tools->addWidget(bottom);
        tools->addWidget(new QLabel(tr("Layers from the top")));
        tools->addWidget(layers, 2);
        auto* actions = new QHBoxLayout;
        tools->addLayout(actions);
        auto button = [this](QBoxLayout* box, const QString& title, auto action) {
            auto* b = new QPushButton(title);
            box->addWidget(b);
            connect(b, &QPushButton::clicked, this, action);
        };
        button(actions, tr("Set layer…"), [this] {
            auto* l = current();
            if (!l || view != original) return;
            const auto index = l->layer;
            QStringList roles{"Copper,Top", "Copper,Bot", "Soldermask,Top", "Soldermask,Bot", "Paste,Top",
                              "Paste,Bot", "Legend,Top", "Legend,Bot", "Profile", "Plated", "NonPlated", "Drill"};
            roles.prepend(view->files[index].role);
            const auto name = QInputDialog::getItem(this, tr("Layer Function"), tr("Choose or enter a function"),
                                                     roles, 0, true).trimmed();
            if (name.isEmpty()) return;
            view->assign(index, name);
            refresh(index);
        });
        button(actions, tr("Colour…"), [this] {
            auto* l = current();
            if (!l) return;
            const auto colour = QColorDialog::getColor(l->colour, this);
            if (colour.isValid()) {
                l->colour = colour;
                refresh(l->layer);
            }
        });
        auto* form = new QFormLayout;
        tools->addLayout(form);
        opacity->setRange(0, 100);
        opacity->setSuffix("%");
        form->addRow(tr("Opacity"), opacity);
        form->addRow(tr("Light net"), nets);
        measure->addItems({tr("Inspect"), tr("Measure edges"), tr("Measure centres")});
        form->addRow(tr("Tool"), measure);
        tools->addWidget(length);
        tools->addWidget(issues, 1);
        issues->setWordWrap(true);
        auto* choices = new QHBoxLayout;
        tools->addLayout(choices);
        button(choices, tr("Compare files…"), [this] { compare(false); });
        button(choices, tr("Compare folder…"), [this] { compare(true); });
        tools->addWidget(back);
        auto* save = new QHBoxLayout;
        tools->addLayout(save);
        button(save, tr("Fit"), [this] { canvas->fit(); });
        button(save, tr("Save picture…"), [this] {
            auto path = QFileDialog::getSaveFileName(this, tr("Save Picture"), {}, tr("SVG (*.svg);;PNG (*.png)"));
            if (path.isEmpty()) return;
            try {
                view->picture(path);
            } catch (const std::exception& e) {
                QMessageBox::warning(this, tr("Save Picture"), QString::fromUtf8(e.what()));
            }
        });
        split->setStretchFactor(0, 1);
        split->setSizes({900, 310});
        info->setTextFormat(Qt::PlainText);
        info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        info->setFixedHeight(fontMetrics().lineSpacing() + 8);
        outer->addWidget(info);
        connect(back, &QPushButton::clicked, this, [this] { display(original); });
        connect(bottom, &QCheckBox::toggled, this, [this](bool below) {
            original->look.fromBelow = view->look.fromBelow = below;
            canvas->boardChanged();
        });
        connect(layers, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
            view->look.layers[layers->row(item)].visible = item->checkState() == Qt::Checked;
            canvas->boardChanged();
        });
        connect(layers, &QListWidget::currentRowChanged, this, [this] {
            QSignalBlocker block(opacity);
            if (auto* l = current()) opacity->setValue(qRound(l->opacity * 100));
        });
        connect(opacity, &QSpinBox::valueChanged, this, [this](int value) {
            if (auto* l = current()) l->opacity = value * .01;
            canvas->boardChanged();
        });
        connect(nets, &QComboBox::currentTextChanged, this, [this](const QString& name) {
            view->light(name);
            canvas->boardChanged();
        });
        connect(measure, &QComboBox::currentIndexChanged, this, [this] {
            start.reset();
            end.reset();
            length->clear();
            canvas->boardChanged();
        });
        display(view);
    }

    ~GerberTab() override { delete canvas; }
};
} // namespace

void MainWindow::openGerberFiles(const QStringList& paths, bool demo) {
    try {
        auto view = waiting([&] { return board::openGerber(paths); });
        auto* tab = new GerberTab(view, m_documents);
        const auto title = tr("Gerber • %1").arg(QFileInfo(paths.front()).fileName());
        const auto index = m_documents->addTab(tab, title);
        m_documents->setCurrentIndex(index);
        m_documents->setTabToolTip(index, paths.join('\n'));
        if (demo)
            spdlog::info("demo gerber-viewer: {} layers, {} shapes, {} nets, {} warnings", view->files.size(),
                         view->scene.size(), view->nets.size(), view->warnings.size());
    } catch (const std::exception& e) {
        if (demo) throw;
        QMessageBox::warning(this, tr("Open Gerber"), QString::fromUtf8(e.what()));
    }
}

} // namespace bl::ui
