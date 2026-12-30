// The parts of a circuit as a whole: --smoke-demo parts-list, with the table on the page and the one to edit them in, where
// several rows are selected. parts-list-page: only the page. parts-list-problems: a list with doubled references and a cell that
// cannot be. number-parts: what numbering again would do. parts-list-check: goes through all of it as a person would, and says what
// is not as it should be.

#include "board/BoardDocument.h"
#include "board/Numbering.h"
#include "board/PageEdit.h"
#include "board/PartsList.h"
#include "board/Pieces.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/NumberingDialog.h"
#include "ui/board/PartsDialog.h"
#include "ui/board/PlaceCommand.h"
#include "ui/board/SchematicView.h"
#include "ui/electrical/TableGrid.h"

#include <QApplication>
#include <QKeyEvent>
#include <QTimer>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {
namespace {

using electrical::kGrid;

struct Stage { // a circuit in the making, on the page `page`
    board::Design& design;
    int page = 0;

    struct Given {
        const char *value = "", *number = "", *maker = "", *footprint = "";
        int turns = 0;
        bool mirrored = false;
    };
    QUuid put(const char* symbol, int x, int y, const Given& given, int unit = 1, QUuid part = {}) {
        const electrical::Symbol& s = *electrical::standardSymbols().find(QLatin1String(symbol));
        if (!design.symbols->find(s.name)) {
            design.keep(s);
        }
        if (part.isNull()) {
            board::Component c{.id = part = QUuid::createUuid(), .reference = board::nextReference(design.circuit, s.prefix), .value = QString::fromUtf8(given.value),
                               .partNumber = QLatin1String(given.number), .symbol = s.name, .footprint = QLatin1String(given.footprint)};
            if (*given.maker) {
                c.fields.append({QStringLiteral("Maker"), QLatin1String(given.maker)});
            }
            design.circuit.components.append(c);
        }
        design.circuit.pages[page].symbols.append({QUuid::createUuid(), part, unit, {{x * kGrid, y * kGrid}, given.turns, given.mirrored}});
        return part;
    }
    planar::Point pin(const QUuid& part, const char* number) const {
        for (const electrical::PlacedSymbol& s : design.circuit.pages.at(page).symbols) {
            if (s.part == part) {
                for (const electrical::Pin& p : board::pinsIn(design)(s)) {
                    if (p.number == QLatin1String(number)) {
                        return s.pose.apply(p.at);
                    }
                }
            }
        }
        return {};
    }
    void wire(planar::Point from, planar::Point to) { wire({from, to}); }
    void wire(const std::vector<planar::Point>& points) { electrical::addWire(design.circuit.pages[page], points); }
    void supply(const char* name, const char* symbol, planar::Point at) {
        design.keep(*electrical::standardSymbols().find(QLatin1String(symbol)));
        design.circuit.pages[page].supplies.append({QUuid::createUuid(), QLatin1String(name), QLatin1String(symbol), {at}});
    }
    void label(const char* text, planar::Point at) {
        design.circuit.pages[page].labels.append({.id = QUuid::createUuid(), .at = at, .text = QLatin1String(text)});
    }
    board::Component& part(const QUuid& id) { return *std::ranges::find(design.circuit.components, id, &board::Component::id); }
};

planar::Point on(int x, int y) { return {x * kGrid, y * kGrid}; }

// Two stages of a filter with their supply, as somebody has drawn them. The supply pins of the amplifier are not placed yet.
void drawFilter(board::Design& design) {
    design.circuit.pages.front().paper = drawing::Paper::A4;
    Stage s{design};
    const char* const c0603 = "C0603";
    const char* const r0603 = "R0603";
    const QUuid in = s.put("connector-04", 12, 72, {"Input", "NW-0430", "Northwind", "Header 1x4", 0, true});
    s.wire({s.pin(in, "4"), on(16, 71), on(16, 69)});
    s.supply("GND", "ground", on(16, 69));
    QUuid amplifier;
    planar::Point from = s.pin(in, "1");
    for (int i = 0; i < 2; ++i) {
        const int x = 20 + 44 * i, y = 74 - i;
        const QUuid r1 = s.put("resistor", x, y, {i ? "4.7k" : "4k7", "", "", r0603}), r2 = s.put("resistor", x + 10, y, {i ? "4.7 kΩ" : "4k7", "", "", r0603});
        const QUuid c1 = s.put("capacitor", x + 5, y - 7, {i ? "0.1u" : "100n", "", "", c0603, 3});
        const QUuid c2 = s.put("capacitor", x + 15, y - 7, {i ? "100 nF" : "100n", "", "", c0603, 3});
        amplifier = s.put("opamp-dual", x + 22, y - 1, {"", "CT-358", "Contoso", "SOIC-8"}, i + 1, amplifier);
        const QUuid load = s.put("resistor", x + 33, y - 1, {i ? "100R" : "100", "FK-100R", "Fabrikam", r0603});
        s.wire(from, s.pin(r1, "1"));
        s.wire(s.pin(r1, "2"), s.pin(r2, "1"));
        s.wire(s.pin(r2, "2"), on(x + 19, y));
        s.wire(on(x + 5, y), s.pin(c1, "1"));
        s.wire(on(x + 15, y), s.pin(c2, "1"));
        s.supply("GND", "ground", s.pin(c1, "2"));
        s.supply("GND", "ground", s.pin(c2, "2"));
        s.wire({on(x + 19, y - 2), on(x + 18, y - 2), on(x + 18, y - 5), on(x + 26, y - 5), on(x + 26, y - 1)}); // back from the output
        s.wire(on(x + 25, y - 1), s.pin(load, "1"));
        from = s.pin(load, "2");
        s.part(load).doNotFit = i == 1;
    }
    s.label("OUT", from);
    s.part(amplifier).alternatives = QList<board::MakerNumber>{{QStringLiteral("Fabrikam"), QStringLiteral("FK-358D")}};
    const QUuid led = s.put("led", 20, 58, {"green", "TS-LG", "Tailspin", "LED0603"}), series = s.put("resistor", 30, 58, {"1k5", "", "", r0603});
    s.wire(s.pin(led, "1"), s.pin(series, "1"));
    s.wire(on(13, 58), s.pin(led, "2"));
    s.label("OUT", on(13, 58));
    s.wire({s.pin(series, "2"), on(34, 58), on(34, 56)});
    s.supply("GND", "ground", on(34, 56));
    for (int i = 0; i < 3; ++i) {
        const QUuid c = i < 2 ? s.put("capacitor", 46 + 10 * i, 58, {i ? "10 µF" : "10u", "NW-10U16", "Northwind", "C1206", 3})
                              : s.put("capacitor", 66, 58, {"22p", "", "", c0603, 3});
        s.supply("+12V", "supply", s.pin(c, "1"));
        s.supply("GND", "ground", s.pin(c, "2"));
    }
}

QList<QUuid> resistorsOf(const board::Design& design) {
    QList<QUuid> all;
    for (const board::Component& c : design.circuit.components) {
        if (c.symbol == QLatin1String("resistor")) {
            all << c.id;
        }
    }
    return all;
}

int columnOf(const TableGrid* table, const QString& key) {
    for (int c = 0; c < table->rows->columnCount(); ++c) {
        if (table->rows->headerData(c, Qt::Horizontal, Qt::DisplayRole) == board::titleOf(key)) {
            return c;
        }
    }
    return 0;
}

template <class D> D* dialogShown() { return qobject_cast<D*>(QApplication::activeModalWidget()); }

} // namespace

void MainWindow::runPartsDemo(const QString& demo) {
    if (demo == QLatin1String("parts-list-check")) {
        checkPartsWindow();
        return;
    }
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    d->transact(tr("Draw"), [&](board::Design& design) {
        drawFilter(design);
        design.drafting.title.push_back({QStringLiteral("Title"), QStringLiteral("Two-Stage Filter")});
        if (demo.startsWith(QLatin1String("parts-list"))) {
            design.circuit.pages.front().tables.append({QUuid::createUuid(), on(10, 51)});
        }
        Stage s{design};
        const QList<QUuid> resistors = resistorsOf(design);
        if (demo.endsWith(QLatin1String("-problems"))) {
            board::rename(design.circuit, resistors.at(3), QStringLiteral("R1"));
            s.part(resistors.at(1)).partNumber = QStringLiteral("CT-358");
        }
        if (demo == QLatin1String("number-parts")) { // as after a few evenings of moving and copying
            for (qsizetype i = 0; i < resistors.size(); ++i) {
                s.part(resistors.at(i)).reference = QStringLiteral("R%1").arg((i * 3 + 4) % resistors.size() + 1);
                s.part(resistors.at(i)).fresh = i > 3;
            }
            s.part(resistors.at(2)).locked = true;
            board::rename(design.circuit, design.circuit.components.front().id, QStringLiteral("INPUT"));
        }
        return true;
    });
    SchematicView* view = m_activeView->board()->schematic();
    view->fit();
    spdlog::info("demo {}: {} components in {} rows", demo.toStdString(), d->circuit().components.size(), board::partsOf(d->design()).size());
    if (demo.endsWith(QLatin1String("-page"))) {
        return;
    }
    QTimer::singleShot(0, this, [demo] {
        if (auto* parts = dialogShown<PartsDialog>()) {
            TableGrid* table = parts->table();
            if (demo.endsWith(QLatin1String("-problems"))) {
                parts->group(false);
                table->rows->setData(table->rows->index(1, columnOf(table, board::column::kFootprint)), QStringLiteral("SOT-23"), Qt::EditRole);
                return;
            }
            // Two rows of capacitors, to give them a maker.
            table->clearSelection();
            for (int r = 0; r < 2; ++r) {
                table->selectionModel()->select(table->filter->index(r, columnOf(table, board::column::kMaker)), QItemSelectionModel::Select);
            }
        } else if (auto* numbers = dialogShown<NumberingDialog>()) {
            numbers->setAll(true);
        }
    });
    demo.startsWith(QLatin1String("parts-list")) ? showPartsList() : numberParts();
}

// Works the commands and the dialogs, each time with one undo step that brings back what was there.
void MainWindow::checkPartsWindow() {
    int right = 0, all = 0;
    const auto expect = [&](bool ok, const char* what) {
        ++all;
        right += ok;
        if (!ok) {
            spdlog::error("parts-list-check: {}", what);
        }
    };
    const auto offered = [&](bool on) {
        return std::ranges::all_of(QStringList{QStringLiteral("board.parts"), QStringLiteral("board.numbers"), QStringLiteral("board.parts.place"),
                                               QStringLiteral("board.unit.next"), QStringLiteral("board.unit.swap")},
                                   [&](const QString& id) { return m_registry->action(id)->isVisible() == on; });
    };
    const auto settled = [] {
        for (int i = 0; i < 4; ++i) { // what is to happen afterwards may ask for more of that
            QApplication::processEvents();
        }
    };
    Settings::global().set("ui.previewBoards", false);
    offerPreviews();
    expect(offered(false), "the commands show without the preview");
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    d->transact(tr("Draw"), [](board::Design& design) {
        drawFilter(design);
        return true;
    });
    settled();
    expect(offered(true), "the commands do not show on a board");
    const board::Design before = d->design();
    SchematicView* view = m_activeView->board()->schematic();
    const auto undone = [&] {
        d->undo();
        settled();
        return board::sameInput(d->design(), before);
    };
    const auto makers = [&] {
        return std::ranges::count_if(d->circuit().components, [](const board::Component& c) {
            return std::ranges::any_of(c.fields, [](const board::Field& f) { return f.name == QLatin1String("Maker") && f.value == QLatin1String("Contoso"); });
        });
    };
    const auto had = makers();
    for (const bool keep : {false, true}) {
        QTimer::singleShot(0, this, [&] {
            auto* parts = dialogShown<PartsDialog>();
            if (!parts) {
                expect(false, "the parts list does not open");
                return;
            }
            TableGrid* table = parts->table();
            for (int r = 0; r < 2; ++r) { // 22p once, and four of 100n
                table->filter->setData(table->filter->index(r, columnOf(table, board::column::kMaker)), QStringLiteral("Contoso"), Qt::EditRole);
            }
            expect(d->previewing() && makers() == had + 5, "the page does not show what is typed");
            table->selectRow(1);
            expect(view->selection().size() == 4, "the parts of the row are not selected on the page");
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(parts, &escape);
            expect(parts->isVisible(), "Esc throws away what was typed");
            keep ? parts->accept() : parts->reject();
        });
        showPartsList();
        settled();
        expect(makers() == (keep ? had + 5 : had), keep ? "OK has not kept the makers" : "Cancel has kept something");
        expect(keep || board::sameInput(d->design(), before), "Cancel has changed the circuit");
    }
    expect(undone(), "the parts list is not one undo step");

    QTimer::singleShot(0, this, [&] {
        if (auto* numbers = dialogShown<NumberingDialog>()) {
            numbers->setAll(true);
            numbers->accept();
        } else {
            expect(false, "the numbering does not open");
        }
    });
    d->transact(tr("Rename"), [](board::Design& design) {
        board::rename(design.circuit, resistorsOf(design).front(), QStringLiteral("R99"));
        return true;
    });
    numberParts();
    settled();
    expect(board::component(d->circuit(), resistorsOf(d->design()).front())->reference == QLatin1String("R1"), "the resistor is not R1 again");
    d->undo();
    expect(board::component(d->circuit(), resistorsOf(d->design()).front())->reference == QLatin1String("R99"), "numbering is not one undo step");
    expect(undone(), "renaming is not undone");

    QList<QUuid> gates;
    QUuid chip;
    for (const electrical::PlacedSymbol& s : before.circuit.pages.front().symbols) {
        if (board::component(before.circuit, s.part)->symbol == QLatin1String("opamp-dual")) {
            gates << s.id;
            chip = s.part;
        }
    }
    view->setSelection(gates);
    settled();
    expect(m_registry->action(QStringLiteral("board.unit.swap"))->isEnabled(), "two selected pieces cannot be swapped");
    m_registry->trigger(QStringLiteral("board.unit.swap"));
    settled();
    const auto& symbols = d->circuit().pages.front().symbols;
    const auto unitOf = [&](const QUuid& id) { return std::ranges::find(symbols, id, &electrical::PlacedSymbol::id)->unit; };
    expect(unitOf(gates.front()) == 2 && unitOf(gates.back()) == 1, "the pieces have not changed places");
    expect(undone(), "swapping is not one undo step");

    m_registry->trigger(QStringLiteral("board.unit.next"));
    settled();
    if (auto* place = dynamic_cast<PlaceCommand*>(m_command.get())) {
        place->put({200.0, 147.0});
        settled();
        expect(board::freePieces(d->design(), chip).isEmpty() && d->circuit().components.size() == before.circuit.components.size(), "the last piece is not placed");
        expect(!m_command, "placing goes on after the last piece");
        expect(undone(), "placing the piece is not one undo step");
    } else {
        expect(false, "the next piece is not offered");
    }

    m_registry->trigger(QStringLiteral("board.parts.place"));
    settled();
    if (auto* tool = dynamic_cast<SheetTool*>(m_command.get())) {
        SheetHit hit;
        hit.at = {25.4, 129.0};
        tool->sheetMoved(hit);
        expect(!tool->overlay().empty(), "the list does not follow the pointer");
        tool->sheetClicked(hit);
        settled();
        expect(d->circuit().pages.front().tables.size() == 1, "the list is not on the page");
        view->setSelection({d->circuit().pages.front().tables.front().id});
        settled();
        m_registry->trigger(QStringLiteral("board.delete"));
        settled();
        expect(d->circuit().pages.front().tables.isEmpty(), "the list on the page cannot be deleted");
        d->undo();
        expect(undone(), "the list on the page is not one undo step");
    } else {
        expect(false, "the list cannot be put on the page");
    }
    view->fit();
    spdlog::info("parts-list-check: {} of {} as they should be", right, all);
}

} // namespace bl::ui
