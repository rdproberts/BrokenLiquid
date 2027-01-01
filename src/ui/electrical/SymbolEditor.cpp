#include "ui/electrical/SymbolEditor.h"

#include "board/Library.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>

namespace bl::ui {
using namespace electrical;

void MainWindow::registerSymbolEditor() {
    m_registry->add({QStringLiteral("electrical.symbol"), tr("Symbol Editor"), tr("Draw a symbol, or make one from a pin table"),
                     QStringLiteral("symbol-editor")}, [this] { openSymbolEditor(); });
    m_registry->add({"help.component", tr("Make a component"), tr("Use a pin table and a starter package"), "symbol-editor"},
                    [this] { showHelp("component"); });
    offerSymbolEditor();
}

void MainWindow::openSymbolEditor(const QString& demo) {
    auto* editor = new SymbolEditor(this);
    editor->setAttribute(Qt::WA_DeleteOnClose);
    editor->show();
    if (!demo.isEmpty()) editor->run(demo);
}

// Offered with circuit boards and with wiring, as chosen in Options.
void MainWindow::offerSymbolEditor() {
    const auto on = [](const char* key) { return Settings::global().get<bool>(key, false); };
    const bool offer = on("ui.previewBoards") || on("ui.previewElectrical") || activeBoard();
    m_registry->action("electrical.symbol")->setVisible(offer);
    m_registry->action("help.component")->setVisible(offer);
}

bool MainWindow::mayCloseSymbolEditors() {
    return std::ranges::all_of(findChildren<QDialog*>(Qt::FindDirectChildrenOnly), [](QDialog* dialog) {
        auto* editor = dynamic_cast<SymbolEditor*>(dialog);
        return !editor || editor->mayDiscard();
    });
}

SymbolEditor::SymbolEditor(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Symbol Editor"));
    resize(1120, 720);
    auto* layout = new QVBoxLayout(this);
    auto* files = new QHBoxLayout;
    auto* names = new QHBoxLayout;
    auto* actions = new QHBoxLayout;
    layout->addLayout(files);
    layout->addLayout(names);
    layout->addLayout(actions);
    auto button = [this](QBoxLayout* row, const QString& label, auto fn, QKeySequence key = {}) {
        auto* b = new QPushButton(label);
        b->setAutoDefault(false);
        if (!key.isEmpty()) b->setShortcut(key);
        row->addWidget(b);
        connect(b, &QPushButton::clicked, this, fn);
    };
    button(files, tr("New"), [this] {
        Symbol next;
        next.name = next.title = tr("New symbol");
        next.prefix = "U";
        next.units.append(SymbolUnit{});
        savedName.clear();
        library = {};
        apply(std::move(next), true);
    });
    button(files, tr("Open…"), [this] { load(false); });
    button(files, tr("Copy symbol…"), [this] { load(true); });
    button(files, tr("From pin table…"), [this] { table(); });
    button(files, tr("Import DXF or SVG…"), [this] { importDrawing(); });
    files->addStretch();
    button(files, tr("Undo"), [this] { step(model.undo()); }, QKeySequence::Undo);
    button(files, tr("Redo"), [this] { step(model.redo()); }, QKeySequence::Redo);
    button(files, tr("Save…"), [this] { save(); }, QKeySequence::Save);
    auto field = [&](const QString& label) {
        auto* box = new QLineEdit;
        names->addWidget(new QLabel(label));
        names->addWidget(box);
        connect(box, &QLineEdit::editingFinished, this, [this] { metadata(); });
        return box;
    };
    name = field(tr("Name"));
    title = field(tr("Title"));
    prefix = field(tr("Prefix"));
    prefix->setMaximumWidth(64);
    supply = new QCheckBox(tr("Supply symbol"));
    supply->setToolTip(tr("Its value is the name of the net it stands on, on all pages, as with +3V3 or GND"));
    names->addWidget(supply);
    connect(supply, &QCheckBox::toggled, this, [this](bool on) { setSupply(on); });
    units = new QComboBox;
    names->addWidget(new QLabel(tr("Unit")));
    names->addWidget(units);
    connect(units, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i < 0 || i >= model.value.units.size()) return;
        model.unit = i;
        refresh(true);
    });
    button(names, tr("Add unit"), [this] {
        auto next = model.value;
        model.unit = int(next.units.size());
        next.units.append(SymbolUnit{unitLetters(model.unit + 1)});
        apply(std::move(next), true);
    });
    button(names, tr("Remove unit"), [this] {
        if (model.value.units.size() <= 1) return;
        auto next = model.value;
        next.units.removeAt(model.unit);
        apply(std::move(next), true);
    });
    tools = new QComboBox;
    tools->addItems({tr("Select"), tr("Line"), tr("Rectangle"), tr("Circle"), tr("Arc"), tr("Filled polygon"),
                     tr("Text"), tr("Pin"), tr("Field")});
    actions->addWidget(tools);
    button(actions, tr("Edit"), [this] {
        auto chosen = active->selection();
        if (!chosen.empty()) edit(chosen.front());
    });
    button(actions, tr("Select bus"), [this] { active->selectGroup(); });
    button(actions, tr("Copy"), [this] { active->change(Edit::Copy); });
    button(actions, tr("Mirror"), [this] { active->change(Edit::Mirror); });
    button(actions, tr("Turn"), [this] { active->change(Edit::Turn); });
    button(actions, tr("Align X"), [this] { active->change(Edit::AlignX); });
    button(actions, tr("Align Y"), [this] { active->change(Edit::AlignY); });
    button(actions, tr("Delete"), [this] { active->change(Edit::Delete); });
    button(actions, tr("Fit"), [this] { first->fitPage(); second->fitPage(); });
    hint = new QLabel;
    layout->addWidget(hint);
    auto* work = new QHBoxLayout;
    layout->addLayout(work, 1);
    auto pane = [&](SymbolStyle style, const QString& heading) {
        auto* side = new QVBoxLayout;
        work->addLayout(side, 1);
        side->addWidget(new QLabel(heading));
        auto* p = new SymbolPane(*this, style);
        side->addWidget(p->canvas, 1);
        return p;
    };
    first = active = pane(SymbolStyle::Iec, tr("IEC"));
    second = pane(SymbolStyle::Ansi, tr("ANSI"));
    auto* review = new QVBoxLayout;
    work->addLayout(review);
    review->addWidget(new QLabel(tr("Symbol check")));
    faults = new QListWidget;
    faults->setMaximumWidth(220);
    faults->setWordWrap(true);
    faults->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    review->addWidget(faults, 1);
    button(review, tr("Make component…"), [this] { makeComponent(); });
    const auto mode = [this] {
        first->setMode();
        second->setMode();
        const QStringList instructions{
            tr("Drag to move. Select bus to move related pins together. Double-click to edit a pin or label."),
            tr("Pick the two ends."), tr("Pick opposite corners."), tr("Pick the centre and a point on the circle."),
            tr("Pick the centre, start and end, going anticlockwise."),
            tr("Pick corners. Pick the first corner again to finish."), tr("Pick the text baseline."),
            tr("Drag from the body edge towards the wire. Both styles share pins."),
            tr("Pick a place for reference, value or another field.")};
        hint->setText(instructions.at(tool()));
    };
    connect(tools, &QComboBox::currentIndexChanged, this, mode);
    model.value.name = model.value.title = tr("New symbol");
    model.value.prefix = "U";
    model.value.units.append(SymbolUnit{});
    saved = fileOf(model.value);
    mode();
    refresh(true);
    QTimer::singleShot(0, this, [this] { first->fitPage(); second->fitPage(); });
}

// symbol-editor: drawn with the mouse, as a person would. symbol-table: the window for a pin table.
// symbol-component: from a pin table to a saved component. symbol-component-choose: stops before it is saved.
void SymbolEditor::run(const QString& demo) {
    const auto text = QStringLiteral("Number,Name,Kind\n1,VCC,power\n2,GND,power\n3-6,D,in\n7,+EN,in\n8-11,Q,out");
    if (demo.startsWith(QLatin1String("symbol-component"))) {
        // TL07xx, revision W, table 4-3, D package.
        QElapsedTimer elapsed;
        elapsed.start();
        name->setText("TL072D");
        title->setText(name->text());
        metadata();
        QTimer::singleShot(0, this, [this] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || dialog->parentWidget() != this) return;
            dialog->findChild<QPlainTextEdit*>()->setPlainText(
                "Number,Name,Kind\n1,1OUT,output\n2,1IN-,input\n3,1IN+,input\n4,VCC-,power-input\n"
                "5,2IN+,input\n6,2IN-,input\n7,2OUT,output\n8,VCC+,power-input");
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            if (dialog->isVisible()) dialog->reject();
        });
        table();
        makeComponent(demo);
        spdlog::info("demo symbol-component: {} ms from table to library", elapsed.elapsed());
        return;
    }
    if (demo == QLatin1String("symbol-table")) {
        QTimer::singleShot(0, this, [this] { table(); });
        QTimer::singleShot(300, this, [text] {
            if (auto* window = QApplication::activeModalWidget()) window->findChild<QPlainTextEdit*>()->setPlainText(text);
        });
        return;
    }
    if (demo == QLatin1String("symbol-supply")) { // a bar that becomes a supply symbol: it gets its pin and shows its name
        Symbol bar{.name = "rail", .title = "Rail", .units = {SymbolUnit{}}};
        for (const double y : {2.54, 3.3}) bar.units.front().iec.push_back({drawing::Curve2::line({-2.54, y}, {2.54, y})});
        apply(std::move(bar), true);
        supply->setChecked(true);
        first->fitPage();
        second->fitPage();
        return;
    }
    apply(fromPins("Latch", pinTable(text)), true);
    QApplication::processEvents(); // painted once, or no place has a pixel
    const auto mouse = [](SymbolPane* pane, QEvent::Type type, drawing::P2 at, Qt::MouseButton button, Qt::MouseButtons down) {
        const QPointF pixel = pane->pixelOf(at);
        QMouseEvent event(type, pixel, pane->canvas->mapToGlobal(pixel), button, down, Qt::NoModifier);
        QApplication::sendEvent(pane->canvas, &event);
        QApplication::processEvents();
    };
    const auto drag = [&](SymbolPane* pane, drawing::P2 from, drawing::P2 to) {
        mouse(pane, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 4; ++i) mouse(pane, QEvent::MouseMove, from + (to - from) * (i / 4.0), Qt::NoButton, Qt::LeftButton);
        mouse(pane, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    const auto pinOf = [&](const char* label) { return *std::ranges::find(model.value.units.front().pins, QString(label), &electrical::Pin::name); };
    const auto middle = [&](const char* label) {
        const auto pin = pinOf(label);
        return drawing::P2{planar::toMm(pin.at.x + (pin.side == Side::Left ? pin.length / 2 : -pin.length / 2)), planar::toMm(pin.at.y)};
    };
    const double grid = planar::toMm(kGrid);
    // One data pin is clicked, its bus selected, and all four are dragged two steps down. The enable pin stays.
    const auto before = pinOf("D0").at, enable = pinOf("+EN").at;
    drag(first, middle("D0"), middle("D0"));
    first->selectGroup();
    const auto chosen = first->selection().size();
    drag(first, middle("D1"), middle("D1") + drawing::P2{0.2, -2 * grid});
    spdlog::info("demo {}: {} pins selected, D0 went {} steps down and {} across, +EN {}", demo.toStdString(), chosen,
                 (before.y - pinOf("D0").at.y) / kGrid, (pinOf("D0").at.x - before.x) / kGrid, pinOf("+EN").at == enable ? "stayed" : "moved");
    step(model.undo());
    spdlog::info("demo {}: undone, D0 is {}", demo.toStdString(), pinOf("D0").at == before ? "back" : "elsewhere");
    // A circle in the ANSI drawing alone.
    tools->setCurrentIndex(Circle);
    for (const drawing::P2 at : {drawing::P2{0, -3 * grid}, drawing::P2{2 * grid, -3 * grid}}) {
        mouse(second, QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        mouse(second, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        mouse(second, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    }
    selectMode();
    const auto& unit = model.value.units.front();
    spdlog::info("demo {}: {} pins, {} shapes in the IEC drawing and {} in the ANSI one, {} problems", demo.toStdString(), unit.pins.size(),
                 unit.iec.size(), unit.ansi.size(), faultsOf(model.value).size());
}

int SymbolEditor::tool() const { return tools->currentIndex(); }
void SymbolEditor::selectMode() { tools->setCurrentIndex(Select); }

void SymbolEditor::choose(SymbolPane* pane) {
    if (active != pane) active->canvas->clearSelection();
    active = pane;
    model.style = active->style;
}

void SymbolEditor::check() {
    faults->clear();
    auto issues = faultsOf(model.value);
    if (issues.empty()) issues << tr("No problems found");
    faults->addItems(issues);
}

void SymbolEditor::refresh(bool fit) {
    name->setText(model.value.name);
    title->setText(model.value.title);
    prefix->setText(model.value.prefix);
    const QSignalBlocker quiet(supply);
    supply->setChecked(model.value.supply);
    const QSignalBlocker block(units);
    units->clear();
    int index = 0;
    for (auto& u : std::as_const(model.value.units)) {
        ++index;
        units->addItem(u.name.isEmpty() ? unitLetters(index) : u.name);
    }
    units->setCurrentIndex(model.unit);
    if (fit) selectMode();
    for (auto* pane : {first, second}) {
        if (fit) {
            pane->canvas->clearSelection();
            pane->fitPage();
        } else pane->canvas->rebuild();
    }
    check();
}

// Undone or done again: the view stays where it is, but what was selected may be something else now.
void SymbolEditor::step(bool done) {
    if (!done) return;
    first->canvas->clearSelection();
    second->canvas->clearSelection();
    refresh();
}

void SymbolEditor::apply(Symbol next, bool fit) {
    model.apply(std::move(next));
    refresh(fit);
}

void SymbolEditor::metadata() {
    auto next = model.value;
    if (next.name == name->text() && next.title == title->text() && next.prefix == prefix->text()) return;
    next.name = name->text().trimmed();
    next.title = title->text().trimmed();
    next.prefix = prefix->text().trimmed();
    apply(std::move(next));
}

void SymbolEditor::setSupply(bool on) {
    if (model.value.supply == on) return;
    apply(electrical::asSupply(model.value, on));
    if (on) hint->setText(tr("A supply has one pin, where its wire ends, and shows its name in the field \"value\"."));
}

bool SymbolEditor::editPin(electrical::Pin& p) {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Pin"));
    QFormLayout form(&dialog);
    QLineEdit number(p.number), label(p.name);
    QComboBox kinds, side;
    const std::array<QString, kPinKinds> kindNames{tr("Not said"), tr("Passive"), tr("Input"), tr("Output"), tr("Both ways"), tr("Tri-state"),
                                                   tr("Open collector"), tr("Open emitter"), tr("Takes power"), tr("Gives power"), tr("Ground"),
                                                   tr("Not connected")};
    for (const QString& kind : kindNames) kinds.addItem(kind);
    kinds.setCurrentIndex(int(p.kind));
    side.addItems({tr("Left"), tr("Right"), tr("Top"), tr("Bottom")});
    side.setCurrentIndex(int(p.side));
    QDoubleSpinBox length;
    length.setRange(0, 200);
    length.setDecimals(3);
    length.setSingleStep(2.54);
    length.setSuffix(tr(" mm"));
    length.setValue(planar::toMm(p.length));
    form.addRow(tr("Number"), &number);
    form.addRow(tr("Name"), &label);
    form.addRow(tr("Kind"), &kinds);
    form.addRow(tr("Side"), &side);
    form.addRow(tr("Length"), &length);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (!dialog.exec()) return false;
    p.number = number.text().trimmed();
    p.name = label.text().trimmed();
    p.kind = PinKind(kinds.currentIndex());
    p.side = Side(side.currentIndex());
    p.length = planar::fromMm(length.value());
    return true;
}

void SymbolEditor::edit(Pick pick) {
    auto next = model.value;
    auto& unit = next.units[model.unit];
    if (pick.type == Element::Pin) {
        if (!editPin(unit.pins[pick.index])) return;
    } else {
        QString* text = nullptr;
        if (pick.type == Element::Field) text = &unit.fields[pick.index].name;
        else if (auto* label = std::get_if<drawing::Label>(&model.shapes(next).at(pick.index).shape)) text = &label->text;
        if (!text) return;
        auto changed = QInputDialog::getText(this, tr("Edit"), tr("Text"), QLineEdit::Normal, *text).trimmed();
        if (changed.isEmpty()) return;
        *text = changed;
    }
    apply(std::move(next));
}

void SymbolEditor::table() {
    if (auto s = pastePins(this, name->text().trimmed(), prefix->text().trimmed())) {
        s->title = title->text();
        model.unit = 0;
        apply(std::move(*s), true);
    }
}

void SymbolEditor::importDrawing() {
    auto path = QFileDialog::getOpenFileName(this, tr("Import outline"), {}, tr("Outlines (*.dxf *.svg)"));
    if (path.isEmpty()) return;
    try {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
        auto drawing = outlines(file.readAll(), path.endsWith(".svg", Qt::CaseInsensitive));
        auto next = model.value;
        auto& lines = model.shapes(next);
        lines.insert(lines.end(), drawing.begin(), drawing.end());
        apply(std::move(next), true);
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Import outline"), QString::fromUtf8(e.what()));
    }
}

void SymbolEditor::start(Symbol symbol, const QUuid& from) {
    savedName = from.isNull() ? QString() : symbol.name;
    library = from;
    model = SymbolEdit();
    model.value = std::move(symbol);
    saved = fileOf(model.value);
    choose(first);
    refresh(true);
}

void SymbolEditor::load(bool copy) {
    try {
        Symbol next;
        if (copy) {
            auto which = QInputDialog::getItem(this, tr("Copy symbol"), tr("Library symbol"), standardSymbols().names(), 0, false);
            if (which.isEmpty()) return;
            next = *standardSymbols().find(which);
            next.name += QStringLiteral("-copy");
            if (!mayDiscard()) return;
        } else {
            const auto& all = board::Libraries::global();
            QString file = QFileDialog::getOpenFileName(this, tr("Open a symbol"), all.ownFolder() + "/symbols", tr("Symbols (*.json)"));
            if (file.isEmpty()) return;
            next = loadSymbol(file);
            if (!mayDiscard()) return;
            // One of a library goes back there. Any other file is only read, and a copy is saved.
            const auto same = [&](const auto& e) { return !e.id.isNull() && QFileInfo(board::symbolFile(e.folder, next.name)) == QFileInfo(file); };
            const auto entry = std::ranges::find_if(all.entries(), same);
            start(std::move(next), entry != all.entries().end() ? entry->id : QUuid());
            return;
        }
        start(std::move(next), {});
        saved.clear();
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Open a symbol"), QString::fromUtf8(e.what()));
    }
}

void SymbolEditor::save() {
    metadata();
    const auto& symbol = model.value;
    auto& all = board::Libraries::global();
    const auto* entry = library.isNull() ? nullptr : all.entry(library);
    const auto file = board::symbolFile(entry ? entry->folder : all.ownFolder(), symbol.name);
    if (savedName != symbol.name && (QFileInfo::exists(file) || standardSymbols().find(symbol.name)) &&
        QMessageBox::question(this, tr("Save symbol"), tr("Replace the symbol %1? Components of the library that use it get this one.")
                                                           .arg(symbol.name)) != QMessageBox::Yes) return;
    if (const auto issues = faultsOf(symbol); !issues.empty() &&
        QMessageBox::question(this, tr("Save symbol"), tr("The check found:\n%1\n\nSave it as it is?").arg(issues.mid(0, 8).join('\n'))) !=
            QMessageBox::Yes) return;
    try {
        library = all.save(symbol, entry ? library : QUuid());
        savedName = symbol.name;
        saved = fileOf(symbol);
        hint->setText(symbol.supply ? tr("Saved in %1. Your Supplies in the circuit's tools offers it for the names you choose.")
                                          .arg(all.entry(library)->library->name())
                                    : tr("Saved. Place Component finds it in %1.").arg(all.entry(library)->library->name()));
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Save symbol"), QString::fromUtf8(e.what()));
    }
}

bool SymbolEditor::mayDiscard() {
    return fileOf(model.value) == saved ||
           QMessageBox::question(this, tr("Symbol Editor"), tr("Discard the unsaved edits?"),
                                 QMessageBox::Discard | QMessageBox::Cancel) == QMessageBox::Discard;
}

void SymbolEditor::reject() {
    if (tool() != Select) selectMode();
    else if (mayDiscard()) QDialog::reject();
}

} // namespace bl::ui
