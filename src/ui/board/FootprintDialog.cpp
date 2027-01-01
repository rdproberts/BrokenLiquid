#include "ui/board/FootprintDialog.h"

#include "board/BoardDocument.h"
#include "board/Library.h"
#include "board/PackageForm.h"
#include "board/ModelFootprint.h"
#include "ui/board/PinPicker.h"
#include "doc/PartFile.h"
#include "ui/board/FootprintPage.h"
#include "ui/board/PartPicture.h"
#include "ui/electrical/SheetCanvas.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
#include <QTabWidget>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

using namespace board;
using planar::fromMm;
using planar::toMm;

QDoubleSpinBox* sizeBox(double value = 0, double minimum = -500, double maximum = 500) {
    auto* s = new QDoubleSpinBox;
    s->setDecimals(6);
    s->setRange(minimum, maximum);
    s->setSingleStep(.1);
    s->setValue(value);
    s->setKeyboardTracking(false);
    return s;
}

QSpinBox* countBox(int value, int low = 1, int high = 5000) {
    auto* s = new QSpinBox;
    s->setRange(low, high);
    s->setValue(value);
    return s;
}

QComboBox* choices(const QStringList& labels) {
    auto* c = new QComboBox;
    c->addItems(labels);
    return c;
}

struct Pair {
    QDoubleSpinBox *x = sizeBox(), *y = sizeBox();
    Point get() const { return {fromMm(x->value()), fromMm(y->value())}; }
    void set(Point p) {
        x->setValue(toMm(p.x));
        y->setValue(toMm(p.y));
    }
    QHBoxLayout* row() {
        auto* layout = new QHBoxLayout;
        layout->addWidget(x);
        layout->addWidget(y);
        return layout;
    }
};

QPushButton* button(QString title, std::function<void()> action) {
    auto* b = new QPushButton(title);
    b->setAutoDefault(false);
    QObject::connect(b, &QPushButton::clicked, b, [b, action = std::move(action)] {
        try {
            action();
        } catch (const std::exception& e) {
            QMessageBox::warning(b, b->text(), QString::fromUtf8(e.what()));
        }
    });
    return b;
}

QHBoxLayout* buttons(std::initializer_list<QWidget*> items) {
    auto* row = new QHBoxLayout;
    for (auto* b : items)
        row->addWidget(b);
    return row;
}

void require(bool good, const QString& problem) {
    if (!good)
        throw std::runtime_error(problem.toStdString());
}

class Editor final : public QDialog {
public:
    Editor(QWidget* parent, BoardDocument* target, bool demo, bool fromPart = false)
        : QDialog(parent), m_board(target) {
        setWindowTitle(tr("Footprint Editor (Preview)"));
        resize(1180, 790);
        auto* layout = new QVBoxLayout(this);
        m_back = button(tr("Save in Library"), [this] { saveBack(); });
        m_back->hide();
        auto* undo = button(tr("Undo"), [this] {
            if (m_edit.undo())
                refresh();
        });
        auto* redo = button(tr("Redo"), [this] {
            if (m_edit.redo())
                refresh();
        });
        undo->setShortcut(QKeySequence::Undo);
        redo->setShortcut(QKeySequence::Redo);
        layout->addLayout(buttons(
            {new QLabel(tr("Name")), m_name,
             button(tr("Open…"),
                    [this] {
                        const auto path = QFileDialog::getOpenFileName(this, tr("Open Footprint"), {},
                                                                       tr("Footprints (*.json)"));
                        if (!path.isEmpty()) {
                            m_edit.open(path);
                            m_saved = m_edit.work();
                            refresh(true);
                        }
                    }),
             m_back, button(tr("Save As…"), [this] { save(); }), undo, redo,
             button(tr("From Package…"), [this] { generate(); }),
             button(tr("From Board…"), [this] { loadBoard(); }),
             button(tr("Apply to Board"), [this] { apply(); }), button(tr("Close"), [this] { reject(); })}));
        auto* row = new QHBoxLayout;
        layout->addLayout(row, 1);
        m_tabs->setMinimumWidth(360);
        row->addWidget(m_tabs, 2);
        makePads();
        makePatterns();
        makeDrawing();
        makeBody();
        auto* right = new QVBoxLayout;
        row->addLayout(right, 4);
        auto* layers = choices({tr("All layers"), tr("Drills"), tr("Prints"), tr("Courtyard"), tr("Paste"),
                                tr("Copper"), tr("Mask")});
        auto* grid = sizeBox(.1, 0, 10);
        auto* fit = button(tr("Fit"), [this] { m_canvas->fit(); });
        right->addLayout(buttons({layers, new QLabel(tr("Grid (mm)")), grid, fit, m_position}));
        right->addWidget(m_canvas, 1);
        m_page.position = [this](QString text) { m_position->setText(text); };
        m_page.place = [this](Point p) {
            try {
                pick(p);
            } catch (const std::exception& e) {
                m_status->setText(QString::fromUtf8(e.what()));
            }
        };
        m_page.move = [this](QList<int> pads, QList<int> prints, Point by) {
            if (pads.empty() && prints.empty())
                return;
            try {
                m_edit.move(pads, prints, by);
                refresh();
            } catch (const std::exception& e) {
                m_status->setText(QString::fromUtf8(e.what()));
            }
        };
        connect(layers, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_page.showOnly(i - 1);
            m_canvas->boardChanged();
        });
        connect(grid, &QDoubleSpinBox::valueChanged, this, [this](double mm) {
            m_canvas->setGrid(mm);
            m_page.grid = mm;
        });
        m_canvas->setGrid(m_page.grid);
        connect(m_canvas, &SheetCanvas::selectionChanged, this, [this] { selection(); });
        connect(m_canvas, &SheetCanvas::deleteRequested, this, [this] { remove(); });
        connect(m_name, &QLineEdit::editingFinished, this, [this] {
            if (m_name->text().trimmed().isEmpty()) {
                m_name->setText(m_edit.drawing().name);
                return;
            }
            m_edit.change([&](Footprint& f) { f.name = m_name->text().trimmed(); });
            refresh();
        });
        connect(m_tabs, &QTabWidget::currentChanged, this, [this] { stopPicking(); });
        auto* select = button(tr("Select / move"), [this] { stopPicking(); });
        right->addLayout(buttons({select, button(tr("Delete selected"), [this] { remove(); }), m_details}));
        m_symbol->addItem(tr("No symbol"));
        QStringList names = electrical::standardSymbols().names();
        if (m_board) {
            m_edit.use(m_board->design().symbols);
            names = m_board->design().symbols->names() + names;
            names.removeDuplicates();
        }
        m_symbol->addItems(names);
        connect(m_symbol, &QComboBox::currentIndexChanged, this, [this](int i) {
            auto work = m_edit.work();
            work.symbol = i ? m_symbol->currentText() : QString();
            work.pins.clear();
            m_edit.set(work);
            refresh();
        });
        for (auto* image : {m_schematic, m_body}) {
            image->setAlignment(Qt::AlignCenter);
            image->setMinimumSize(150, 110);
        }
        auto* compare = new QVBoxLayout;
        compare->addWidget(m_symbol);
        compare->addWidget(m_status);
        m_status->setWordWrap(true);
        m_issues->setMaximumHeight(88);
        compare->addWidget(m_issues);
        auto* previews = new QHBoxLayout;
        previews->addWidget(m_schematic);
        previews->addLayout(compare, 1);
        previews->addWidget(m_body);
        right->addLayout(previews);
        auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
        connect(esc, &QShortcut::activated, this, [this] { stopPicking(); });
        m_outline->setMaximumHeight(90);
        connect(&m_source, &QFileSystemWatcher::fileChanged, this, [this] {
            m_status->setText(tr("The model file changed. Use Body → Review changes."));
        });
        if (fromPart) {
            exampleModel(m_edit);
            m_saved = m_edit.work();
            m_tabs->setCurrentIndex(m_tabs->count() - 1);
        }
        if (demo) {
            auto work = m_edit.work();
            work.symbol = "connector-08";
            m_edit.set(work);
            m_edit.generate(example());
            m_saved = m_edit.work();
        }
        refresh(true);
        if (demo)
            spdlog::info("demo footprint-editor: {} pads, {} problems", m_edit.drawing().pads.size(),
                         m_edit.problems().size());
    }

    void inspect(const FootprintWork& work, const std::shared_ptr<const electrical::Symbol>& symbol,
                 const QString& library) {
        if (symbol) {
            auto symbols = std::make_shared<electrical::SymbolSet>();
            symbols->add(*symbol);
            m_edit.use(symbols);
            if (m_symbol->findText(symbol->name) < 0)
                m_symbol->addItem(symbol->name);
        }
        m_library = library;
        m_back->setVisible(!library.isEmpty());
        m_edit.set(work);
        m_saved = work;
        refresh(true);
    }

    ~Editor() override { delete m_canvas; } // the scene outlives the canvas

    void showEvent(QShowEvent* event) override {
        QDialog::showEvent(event);
        m_canvas->fit();
    }

    void reject() override {
        if (m_saved != m_edit.work() &&
            QMessageBox::question(this, tr("Footprint"), tr("Discard unsaved edits?"),
                                  QMessageBox::Discard | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Discard)
            return;
        QDialog::reject();
    }

private:
    static Package example() {
        Package p;
        p.name = "SO-8";
        p.kind = PackageKind::SmallOutline;
        p.pins = 8;
        p.pitch = 1.27;
        p.span = {5.8, 6.2};
        p.foot = {.4, 1.};
        p.leadWidth = {.31, .51};
        p.bodyAcross = {3.8, 4.};
        p.bodyAlong = {4.8, 5};
        p.height = 1.75;
        return p;
    }
    void generate() {
        if (auto p = packageDialog(this, m_edit.work().package.value_or(example()))) {
            m_edit.generate(*p);
            refresh(true);
        }
    }
    void loadBoard() {
        require(m_board && !m_board->design().footprints.empty(),
                tr("There are no footprints on this board."));
        const auto name = QInputDialog::getItem(this, tr("From Board"), tr("Footprint"),
                                                m_board->design().footprints.keys(), 0, false);
        if (name.isEmpty())
            return;
        FootprintWork work{*m_board->design().footprints.value(name)};
        if (work.drawing.seat)
            work.model = m_board->design().models.value(work.drawing.seat->file);
        for (const auto& part : m_board->design().parts) {
            if (const auto* choice = part->choice(name)) {
                work.symbol = part->symbol;
                work.package = choice->package;
                if (work.drawing.seat && !choice->model.isEmpty()) {
                    work.drawing.seat->file = choice->model;
                    work.model = m_board->design().models.value(choice->model);
                }
                work.pins = choice->pins;
                break;
            }
        }
        m_edit.set(work);
        m_saved = m_edit.work();
        refresh(true);
    }
    void apply() {
        require(m_board, tr("Open a board first."));
        const auto& drawing = m_edit.drawing();
        if (m_board->design().footprints.contains(drawing.name) &&
            QMessageBox::question(
                this, tr("Replace Footprint"),
                tr("Replace %1 for every component using it on this board?").arg(drawing.name)) !=
                QMessageBox::Yes)
            return;
        m_board->transact(tr("Edit footprint"), [&](Design& d) {
            applyModel(d, m_edit.work());
            return true;
        });
        m_saved = m_edit.work();
        m_status->setText(m_board->design().layout.placements.isEmpty()
                              ? tr("Applied to the board.")
                              : tr("Applied to the board. Parts that are placed already follow with Update from Schematic."));
    }
    void saveBack() {
        const auto& drawing = m_edit.drawing();
        if (QMessageBox::question(this, tr("Save in Library"),
                                  tr("Replace %1 for every component of the library that uses it?").arg(drawing.name)) !=
            QMessageBox::Yes)
            return;
        board::saveModel(m_library, m_edit.work());
        m_saved = m_edit.work();
        m_status->setText(tr("Saved in the library."));
    }
    void save() {
        const auto path = QFileDialog::getSaveFileName(
            this, tr("Save Footprint"), m_edit.drawing().name + ".json", tr("Footprints (*.json)"));
        if (!path.isEmpty()) {
            m_edit.save(path);
            m_saved = m_edit.work();
        }
    }
    QFormLayout* tab(const QString& title) {
        auto* page = new QWidget;
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(page);
        m_tabs->addTab(scroll, title);
        auto* form = new QFormLayout(page);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        return form;
    }
    void makePads() {
        auto* form = tab(tr("Pad"));
        form->addRow(tr("Number"), m_number);
        form->addRow(tr("Shape"), m_shape);
        form->addRow(tr("Centre X, Y"), m_at.row());
        m_size.set({1500000, 1000000});
        form->addRow(tr("Width, height"), m_size.row());
        form->addRow(tr("Corner radius"), m_corner);
        form->addRow(tr("Angle (°)"), m_angle);
        form->addRow(m_bottom);
        form->addRow(tr("Hole X, Y"), m_drill.row());
        m_plated->setChecked(true);
        form->addRow(m_plated);
        form->addRow(tr("Mask"), buttons({m_mask, m_maskBy}));
        form->addRow(tr("Paste"), buttons({m_paste, m_pasteBy}));
        form->addRow(tr("Polygon vertices"), m_outline);
        form->addRow(buttons({button(tr("Draw polygon"),
                                     [this] {
                                         m_shape->setCurrentIndex(4);
                                         start(Mode::Polygon);
                                     }),
                              button(tr("From sketch…"), [this] { sketch(); })}));
        form->addRow(buttons({button(tr("Add pad"), [this] { addPad(); }),
                              button(tr("Place on canvas"), [this] { start(Mode::Pad); })}));
        form->addRow(button(tr("Update selected pad"), [this] {
            const auto ids = indices();
            require(ids.size() == 1, tr("Select one pad."));
            m_edit.change([&](Footprint& f) { f.pads[ids.front()] = pad(); });
            refresh();
        }));
        auto* hint = new QLabel(
            tr("Sizes in mm. Use width for a circle. Two different hole sizes make a slot. Mask and paste "
               "expansion is per side. Polygon points are relative to the centre, one X Y pair per line."));
        hint->setWordWrap(true);
        form->addRow(hint);
        connect(m_mask, &QComboBox::currentIndexChanged, this,
                [this](int i) { m_maskBy->setEnabled(i == 1); });
        connect(m_paste, &QComboBox::currentIndexChanged, this,
                [this](int i) { m_pasteBy->setEnabled(i == 1); });
        m_maskBy->setEnabled(false);
        m_pasteBy->setEnabled(false);
    }
    void sketch() {
        const auto file =
            QFileDialog::getOpenFileName(this, tr("Sketch from Part"), {}, tr("Parts (*.blpart)"));
        if (file.isEmpty())
            return;
        const auto part = doc::loadPart(file);
        require(part.ok, part.error);
        QStringList names;
        for (const auto& s : part.model.sketches)
            names << s.name;
        require(!names.empty(), tr("This part has no sketches."));
        const auto name = QInputDialog::getItem(this, tr("Sketch"), tr("Closed outline"), names, 0, false);
        if (name.isEmpty())
            return;
        const auto points = padOutline(part.model.sketches[names.indexOf(name)].sketch);
        m_shape->setCurrentIndex(4);
        m_outline->setPlainText(textOf(points));
    }
    static QString textOf(const QList<Point>& points) {
        QStringList text;
        for (auto p : points)
            text << QString("%1 %2").arg(toMm(p.x), 0, 'f', 6).arg(toMm(p.y), 0, 'f', 6);
        return text.join("\n");
    }
    static QList<Point> pointsOf(QPlainTextEdit* box) {
        QList<Point> out;
        for (auto row : box->toPlainText().split('\n', Qt::SkipEmptyParts)) {
            const auto xy = row.replace(',', ' ').simplified().split(' ');
            bool a = false, b = false;
            const double x = xy.value(0).toDouble(&a), y = xy.value(1).toDouble(&b);
            require(xy.size() == 2 && a && b && std::abs(x) <= 500 && std::abs(y) <= 500,
                    tr("Enter one X Y pair per line in mm, within 500 mm of the origin."));
            out.append({fromMm(x), fromMm(y)});
        }
        return out;
    }
    Pad pad() const {
        Pad p;
        p.number = m_number->text().trimmed();
        p.shape = PadShape(m_shape->currentIndex());
        p.at = m_at.get();
        p.angle = m_angle->value();
        p.bottom = m_bottom->isChecked();
        if (p.shape == PadShape::Polygon)
            p.outline = pointsOf(m_outline);
        else {
            p.size = m_size.get();
            if (p.shape == PadShape::Circle)
                p.size.y = p.size.x;
            if (p.shape == PadShape::Rounded)
                p.corner = fromMm(m_corner->value());
        }
        const auto drill = m_drill.get();
        if (drill != Point{})
            p.hole = Hole{drill.x, drill.y, m_plated->isChecked()};
        p.hasMask = m_mask->currentIndex() != 2;
        if (m_mask->currentIndex() == 1)
            p.mask = fromMm(m_maskBy->value());
        p.hasPaste = m_paste->currentIndex() != 2;
        if (m_paste->currentIndex() == 1)
            p.paste = fromMm(m_pasteBy->value());
        return p;
    }
    void addPad() {
        m_canvas->clearSelection(); // or the form would go back to the selected pad's numbers
        m_edit.change([&](Footprint& f) { f.pads << pad(); });
        if (m_mode == Mode::Polygon)
            stopPicking();
        bool ok = false;
        int last = m_number->text().toInt(&ok);
        if (ok && last < 999999999)
            m_number->setText(QString::number(last + 1));
        refresh();
        if (m_edit.drawing().pads.size() == 1)
            m_canvas->fit();
    }
    void read(const Pad& p) {
        m_number->setText(p.number);
        m_shape->setCurrentIndex(int(p.shape));
        m_at.set(p.at);
        m_size.set(p.size);
        m_angle->setValue(p.angle);
        m_corner->setValue(toMm(p.corner));
        m_bottom->setChecked(p.bottom);
        m_drill.set(p.hole ? Point{p.hole->width, p.hole->height} : Point{});
        m_plated->setChecked(!p.hole || p.hole->plated);
        m_mask->setCurrentIndex(!p.hasMask ? 2 : p.mask ? 1 : 0);
        m_paste->setCurrentIndex(!p.hasPaste ? 2 : p.paste ? 1 : 0);
        m_maskBy->setValue(toMm(p.mask.value_or(0)));
        m_pasteBy->setValue(toMm(p.paste.value_or(0)));
        m_outline->setPlainText(textOf(p.outline));
    }
    void makePatterns() {
        auto* form = tab(tr("Pattern"));
        auto* explain = new QLabel(tr("Set up the first pad on the Pad tab. A circular pattern starts there "
                                      "and turns about the centre."));
        explain->setWordWrap(true);
        form->addRow(explain);
        form->addRow(tr("Layout"), m_pattern);
        form->addRow(tr("Columns / count"), m_columns);
        form->addRow(tr("Rows"), m_rows);
        m_pitch.set({2540000, 2540000});
        form->addRow(tr("Pitch X, Y"), m_pitch.row());
        form->addRow(tr("Circle centre"), m_centre.row());
        form->addRow(tr("Sweep (°)"), m_sweep);
        form->addRow(tr("Prefix"), m_prefix);
        form->addRow(tr("First, step"), buttons({m_start, m_step}));
        form->addRow(m_snake);
        form->addRow(button(tr("Add pattern"), [this] {
            const int kind = m_pattern->currentIndex();
            PadPattern p{m_columns->value(), kind == 1 ? m_rows->value() : 1, m_pitch.get()};
            if (kind == 2)
                p.centre = m_centre.get();
            p.sweep = m_sweep->value();
            p.prefix = m_prefix->text();
            p.start = m_start->value();
            p.step = m_step->value();
            p.snake = m_snake->isChecked();
            m_edit.pattern(pad(), p);
            refresh(true);
        }));
        form->addRow(button(tr("Renumber selection in pick order"), [this] {
            m_edit.number(indices(), m_prefix->text(), m_start->value(), m_step->value());
            refresh();
        }));
        form->addRow(tr("Copy by X, Y"), m_by.row());
        form->addRow(buttons({m_mx, m_my}));
        form->addRow(button(tr("Copy selected pads"), [this] {
            m_edit.copy(indices(), m_by.get(), m_mx->isChecked(), m_my->isChecked());
            refresh(true);
        }));
        form->addRow(tr("Centre distance"), m_length);
        form->addRow(button(tr("Move second pad to distance"), [this] {
            const auto ids = indices();
            require(ids.size() == 2, tr("Select two pads with Ctrl."));
            m_edit.dimension(ids[0], ids[1], m_length->value());
            refresh();
        }));
        auto* hint = new QLabel(tr("Ctrl-click pads in order. With two pads selected the measured distance "
                                   "appears below the canvas."));
        hint->setWordWrap(true);
        form->addRow(hint);
    }
    void makeDrawing() {
        auto* form = tab(tr("Draw"));
        form->addRow(tr("Draw"), m_kind);
        for (auto k : {LayerKind::Silkscreen, LayerKind::Notes, LayerKind::Mask, LayerKind::Paste,
                       LayerKind::Copper, LayerKind::Courtyard, LayerKind::Outline})
            for (bool bottom : {false, true})
                if (!bottom || k != LayerKind::Outline)
                    m_layer->addItem(QString::fromStdString(keyOf({k, bottom})));
        form->addRow(tr("Layer"), m_layer);
        form->addRow(tr("Stroke"), m_stroke);
        form->addRow(tr("Radius"), m_radius);
        form->addRow(tr("Start, sweep (°)"), buttons({m_from, m_arc}));
        form->addRow(tr("Text"), m_text);
        form->addRow(tr("Height, angle"), buttons({m_height, m_turn}));
        form->addRow(tr("Points X Y"), m_points);
        auto* hint =
            new QLabel(tr("Pick points or type one pair per line. A line needs two ends, an area or "
                          "courtyard at least three points. For arcs, marks and text give one centre."));
        hint->setWordWrap(true);
        form->addRow(hint);
        form->addRow(buttons({button(tr("Pick points"), [this] { start(Mode::Draw); }),
                              button(tr("Apply drawing"), [this] { draw(); })}));
        form->addRow(tr("Existing"), m_prints);
        form->addRow(button(tr("Remove print"), [this] {
            const int index = m_prints->currentIndex();
            if (index < 0)
                return;
            m_canvas->clearSelection();
            m_edit.remove({}, {index});
            refresh();
        }));
    }
    void draw() {
        const auto v = pointsOf(m_points);
        const auto type = m_kind->currentIndex();
        require((type == 0 && v.size() == 2) || ((type == 2 || type == 5) && v.size() >= 3) ||
                    ((type == 1 || type == 3 || type == 4) && v.size() == 1),
                tr("Check the number of points for this item."));
        const auto width = fromMm(m_stroke->value());
        const Layer on = *layer(m_layer->currentText().toStdString());
        if (type == 4)
            m_edit.markPinOne(v[0], on.bottom, width);
        else m_edit.change([&](Footprint& f) {
            switch (type) {
            case 0:
                f.prints << Print{on, PrintLine{v[0], v[1], width}};
                break;
            case 1:
                f.prints << Print{
                    on, PrintArc{v[0], fromMm(m_radius->value()), width, m_from->value(), m_arc->value()}};
                break;
            case 2:
                f.prints << Print{on, PrintArea{v}};
                break;
            case 3:
                f.prints << Print{
                    on, PrintText{v[0], m_text->text(), fromMm(m_height->value()), width, m_turn->value()}};
                break;
            case 5:
                f.courtyard = v;
                break;
            }
        });
        stopPicking();
        refresh();
    }
    void makeBody() {
        auto* form = tab(tr("Body"));
        form->addRow(buttons({button(tr("From model…"), [this] {
                                  pickModel(this, m_edit, true);
                                  refresh(true);
                              }),
                              button(tr("Fit model to pads…"), [this] {
                                  require(m_edit.drawing().pads.size() > 1, tr("Draw the pads first, or use From model."));
                                  pickModel(this, m_edit, false);
                                  refresh(true);
                              })}));
        m_review = button(tr("Review changes…"), [this] {
            refreshMountedModel(this, m_edit);
            refresh(true);
        });
        form->addRow(buttons({m_review, button(tr("Save component…"), [this] {
                                  saveMountedPart(this, m_edit);
                              })}));
        form->addRow(tr("Name"), m_part);
        form->addRow(tr("Offset X, Y"), m_offset.row());
        form->addRow(tr("Offset Z"), m_z);
        form->addRow(tr("Turn X, Y (°)"), buttons({m_rx, m_ry}));
        form->addRow(tr("Turn Z (°)"), m_rz);
        form->addRow(tr("Height"), m_above);
        form->addRow(button(tr("Set body position"), [this] {
            m_edit.change([&](Footprint& f) {
                f.body = {m_part->text(),
                          {m_offset.x->value(), m_offset.y->value(), m_z->value()},
                          {m_rx->value(), m_ry->value(), m_rz->value()},
                          m_above->value()};
            });
            refresh();
        }));
        auto* hint = new QLabel(tr("The cyan axes show the body origin and direction on the footprint. The "
                                   "picture shows how it stands on the board."));
        hint->setWordWrap(true);
        form->addRow(hint);
    }
    enum class Mode { Select, Pad, Polygon, Draw };
    void start(Mode mode) {
        m_mode = mode;
        m_page.vertices.clear();
        m_canvas->setTool(&m_page);
        if (mode == Mode::Draw)
            m_points->clear();
        if (mode == Mode::Polygon)
            m_outline->clear();
        m_details->setText(tr("Click to place · Esc to select"));
    }
    void stopPicking() {
        m_mode = Mode::Select;
        m_canvas->setTool(nullptr);
        m_page.vertices.clear();
        m_canvas->boardChanged();
        selection();
    }
    void pick(Point point) {
        if (m_mode == Mode::Pad) {
            m_at.set(point);
            addPad();
        } else {
            m_page.vertices << point;
            if (m_mode == Mode::Polygon) {
                auto local = m_page.vertices;
                for (auto& p : local)
                    p = planar::turned(p - m_at.get(), -m_angle->value());
                m_outline->setPlainText(textOf(local));
            } else
                m_points->setPlainText(textOf(m_page.vertices));
        }
    }
    QList<int> indices() const { return m_page.selected(m_canvas->selection()); }
    void selection() {
        const auto ids = indices();
        if (ids.size() == 1)
            read(m_edit.pad(ids[0]));
        if (ids.size() == 2) {
            const double distance = m_edit.measure(ids[0], ids[1]);
            m_length->setValue(distance);
            m_details->setText(tr("Centre distance %1 mm").arg(distance, 0, 'f', 6));
        } else if (m_mode == Mode::Select)
            m_details->setText(tr("%1 pads · %2 selected").arg(m_edit.drawing().pads.size()).arg(ids.size()));
        if (m_canvas->selection().size() == 1) {
            const auto print = m_page.prints.indexOf(m_canvas->selection()[0]);
            if (print >= 0)
                m_prints->setCurrentIndex(int(print));
        }
    }
    void remove() {
        const auto pads = indices(), prints = m_page.selectedPrints(m_canvas->selection());
        m_canvas->clearSelection();
        m_edit.remove(pads, prints);
        refresh();
    }
    void refresh(bool fit = false) {
        const auto& work = m_edit.work();
        const auto& d = work.drawing;
        if (fit) {
            const QSignalBlocker hold(m_canvas);
            m_canvas->clearSelection();
            stopPicking();
        }
        m_name->setText(d.name);
        m_page.rebuild();
        m_canvas->rebuild();
        if (fit)
            m_canvas->fit();
        selection();
        const QSignalBlocker block(m_symbol);
        m_symbol->setCurrentIndex(std::max(0, m_symbol->findText(work.symbol)));
        const auto& b = d.body;
        m_part->setText(b.name);
        m_offset.x->setValue(b.offset[0]);
        m_offset.y->setValue(b.offset[1]);
        m_z->setValue(b.offset[2]);
        m_rx->setValue(b.turn[0]);
        m_ry->setValue(b.turn[1]);
        m_rz->setValue(b.turn[2]);
        m_above->setValue(b.height);
        m_prints->clear();
        const QStringList types{tr("Line"), tr("Arc"), tr("Area"), tr("Text")};
        for (const auto& p : d.prints)
            m_prints->addItem(QString("%1  %2  %3")
                                  .arg(m_prints->count() + 1)
                                  .arg(types[p.shape.index()], QString::fromStdString(keyOf(p.layer))));
        const auto source = d.seat ? d.seat->source : QString();
        m_review->setEnabled(!source.isEmpty());
        if (!m_source.files().contains(source)) {
            if (!m_source.files().empty()) m_source.removePaths(m_source.files());
            if (!source.isEmpty()) m_source.addPath(source);
        }
        m_status->setText(d.seat ? (work.detached ? tr("Model with hand-edited pads") : tr("From model"))
                          : work.detached ? tr("Edited · no longer tied to package dimensions")
                          : work.package ? tr("From package dimensions")
                                         : tr("Manual footprint"));
        m_issues->clear();
        m_issues->addItems(m_edit.problems());
        if (!m_issues->count())
            m_issues->addItem(tr("No footprint problems found"));
        if (d.seat) m_issues->addItems(checkSeat(d).spaces);
        m_schematic->clear();
        if (const auto* symbol = m_edit.symbol()) {
            QPixmap pix(150, 110);
            pix.fill(Qt::transparent);
            QPainter painter(&pix);
            paintSymbol(painter, QRectF(4, 4, 142, 102), *symbol, electrical::SymbolStyle::Iec,
                        palette().text().color());
            painter.end();
            m_schematic->setPixmap(pix);
        } else
            m_schematic->setText(tr("Choose a symbol"));
        if (m_seen != work.package || m_bytes != work.model || m_stands != d.body) {
            m_bytes = work.model;
            m_stands = d.body;
            m_seen = work.package;
            m_body->clear();
            if (work.package || (d.seat && !work.model.isEmpty())) {
                WholePart whole;
                if (d.seat) addModel(whole, work);
                else {
                    whole.part.footprints.append(FootprintChoice{d.name, work.package});
                    whole.footprints.insert(d.name, std::make_shared<const Footprint>(d));
                }
                const auto img = bodyPicture(whole, d.name, 110);
                if (!img.isNull())
                    m_body->setPixmap(QPixmap::fromImage(img));
                else
                    m_body->setText(tr("Preview unavailable"));
            } else
                m_body->setText(tr("No package"));
        }
    }
    QPointer<BoardDocument> m_board;
    FootprintEdit m_edit{tr("Footprint")};
    FootprintWork m_saved = m_edit.work();
    FootprintPage m_page{m_edit};
    SheetCanvas* m_canvas = new SheetCanvas(m_page, this);
    Mode m_mode = Mode::Select;
    std::optional<Package> m_seen;
    QByteArray m_bytes;
    board::FootprintBody m_stands; // as in the picture
    QFileSystemWatcher m_source;
    QPushButton* m_review = nullptr;
    QTabWidget* m_tabs = new QTabWidget;
    QLabel *m_position = new QLabel(tr("mm")), *m_status = new QLabel, *m_details = new QLabel,
           *m_schematic = new QLabel, *m_body = new QLabel(tr("No package"));
    QListWidget* m_issues = new QListWidget;
    QLineEdit *m_name = new QLineEdit, *m_number = new QLineEdit("1"), *m_prefix = new QLineEdit,
              *m_text = new QLineEdit("{reference}"), *m_part = new QLineEdit;
    QComboBox *m_symbol = new QComboBox,
              *m_shape =
                  choices({tr("Circle"), tr("Rectangle"), tr("Rounded"), tr("Obround"), tr("Polygon")}),
              *m_mask = choices({tr("Auto"), tr("Expand by"), tr("None")}),
              *m_paste = choices({tr("Auto"), tr("Expand by"), tr("None")}),
              *m_pattern = choices({tr("Row"), tr("Grid"), tr("Circle")}),
              *m_kind =
                  choices({tr("Line"), tr("Arc"), tr("Area"), tr("Text"), tr("Pin 1 mark"), tr("Courtyard")}),
              *m_layer = new QComboBox, *m_prints = new QComboBox;
    Pair m_at, m_size, m_drill, m_centre, m_pitch, m_by, m_offset;
    QDoubleSpinBox *m_angle = sizeBox(0, -360, 360), *m_corner = sizeBox(.2, 0), *m_maskBy = sizeBox(.05),
                   *m_pasteBy = sizeBox(), *m_stroke = sizeBox(.15, .001), *m_height = sizeBox(1, .001),
                   *m_from = sizeBox(0, -360, 360), *m_arc = sizeBox(90, .001, 360),
                   *m_turn = sizeBox(0, -360, 360), *m_radius = sizeBox(1, .001), *m_z = sizeBox(),
                   *m_above = sizeBox(0, 0), *m_rx = sizeBox(), *m_ry = sizeBox(), *m_rz = sizeBox(),
                   *m_sweep = sizeBox(360, -360, 360), *m_length = sizeBox(1, 0, 1500);
    QSpinBox *m_columns = countBox(4), *m_rows = countBox(2), *m_step = countBox(1, -5000),
             *m_start = countBox(1, 0);
    QCheckBox *m_bottom = new QCheckBox(tr("Bottom side")), *m_plated = new QCheckBox(tr("Plated")),
              *m_snake = new QCheckBox(tr("Reverse alternate rows")), *m_mx = new QCheckBox(tr("Reverse X")),
              *m_my = new QCheckBox(tr("Reverse Y"));
    QPlainTextEdit *m_outline = new QPlainTextEdit, *m_points = new QPlainTextEdit;
    QPushButton* m_back = nullptr;
    QString m_library; // the folder of the one it came from
};

} // namespace

QDialog* editFootprint(QWidget* parent, board::BoardDocument* target, const board::FootprintWork& work,
                       const std::shared_ptr<const electrical::Symbol>& symbol, const QString& library) {
    auto* dialog = new Editor(parent, target, false);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->inspect(work, symbol, library);
    dialog->open();
    return dialog;
}

void showFootprintEditor(QWidget* parent, board::BoardDocument* target, bool demo, bool fromPart) {
    auto* dialog = new Editor(parent, target, demo, fromPart);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}
} // namespace bl::ui
