// Pages that belong together: --smoke-demo schematic-output. A board of five pages with signals that go on, a block drawn twice
// and the parts list. -follow: after a double click on a page mark. -file: the PDF is written, in colour, beside the picture of the
// smoke test if BL_DEMO_FILES says where. -export and -print: with that dialog open. -paste: a sensor with its wires is about to be
// pasted into another board. -many: 100 pages are being written, and how long the window was busy at a stretch.

#include "board/BoardDocument.h"
#include "board/BusJoin.h"
#include "board/CircuitCopy.h"
#include "board/NetEdit.h"
#include "board/PageOutput.h"
#include "board/PartsTable.h"
#include "core/Settings.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/PagesDialog.h"
#include "ui/board/PlaceCommand.h"
#include "ui/board/SchematicView.h"

#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {

using planar::Point;

namespace {

Point on(int x, int y) { return {x * electrical::kGrid, y * electrical::kGrid}; }
drawing::P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

// Draws on one page after the other.
class Draft {
public:
    explicit Draft(board::Design& design) : m_design(design) {}

    board::Page& page() { return m_design.circuit.pages[m_page]; }
    void next(const QString& name) {
        board::addPage(m_design, name);
        m_page = static_cast<int>(m_design.circuit.pages.size()) - 1;
    }

    // A box with pins on its sides, from the top. An empty name leaves a place free.
    void chip(const QString& reference, const QString& name, const QStringList& left, const QStringList& right, Point at) {
        const int rows = static_cast<int>(std::max(left.size(), right.size()));
        if (!m_design.symbols->find(name)) {
            electrical::Symbol symbol{.name = name, .title = name, .prefix = QStringLiteral("U")};
            electrical::SymbolUnit unit;
            for (const bool isLeft : {true, false}) {
                const QStringList& names = isLeft ? left : right;
                for (int i = 0; i < names.size(); ++i) {
                    if (!names[i].isEmpty()) {
                        unit.pins.append({.number = QString::number(unit.pins.size() + 1), .name = names[i], .at = on(isLeft ? -6 : 6, rows - 2 * i),
                                          .side = isLeft ? electrical::Side::Left : electrical::Side::Right, .length = electrical::kGrid});
                    }
                }
            }
            const drawing::P2 a = mm(on(-5, -rows)), b = mm(on(5, rows + 2));
            unit.iec.push_back({drawing::Curve2::polyline({a, {b.x, a.y}, b, {a.x, b.y}, a})});
            unit.fields = {{"reference", {a.x, b.y + 0.8}, drawing::TextAlign::Left}, {"value", {a.x, a.y - 2.6}, drawing::TextAlign::Left}};
            symbol.units.append(unit);
            m_design.keep(symbol);
        }
        put(name, reference, name, at);
    }
    void part(const char* symbol, const QString& reference, const QString& value, Point at, int turns = 0) {
        m_design.keep(*electrical::standardSymbols().find(QLatin1String(symbol)));
        put(QLatin1String(symbol), reference, value, at, turns);
    }
    Point pin(const QString& reference, const QString& name) const { // by its name or its number
        const auto pins = board::pinsIn(m_design);
        for (const electrical::PlacedSymbol& s : m_design.circuit.pages.at(m_page).symbols) {
            for (const electrical::Pin& p : pins(s)) {
                if (board::component(m_design.circuit, s.part)->reference == reference && (p.name == name || p.number == name)) {
                    return s.pose.apply(p.at);
                }
            }
        }
        spdlog::error("demo: there is no pin {} at {}", name.toStdString(), reference.toStdString());
        return {};
    }
    void wire(std::vector<Point> path) { electrical::addWire(page(), path); }
    void label(const QString& name, Point at, bool port = false) {
        const QUuid id = board::addLabel(m_design, page().id, at, name);
        std::ranges::find(page().labels, id, &electrical::Label::id)->port = port;
    }
    // A wire away from the pin, with a name at its end.
    void lead(const QString& reference, const QString& pinName, int length, const QString& name, bool port = false) {
        const Point from = pin(reference, pinName), to = from + on(length, 0);
        wire({from, to});
        label(name, to, port);
    }
    void bus(const QString& name, Point from, Point to) {
        electrical::addBus(page(), {from, to});
        label(name, to);
    }
    void join(const QString& busName, const QString& reference, const QString& first) {
        const auto label = std::ranges::find(page().labels, busName, &electrical::Label::text);
        const QUuid symbol = symbolOf(reference);
        const auto pins = board::pinsIn(m_design)(*std::ranges::find(page().symbols, symbol, &electrical::PlacedSymbol::id));
        const auto start = std::ranges::find(pins, first, &electrical::Pin::name);
        const board::BusJoined done = board::joinBus(m_design, {.page = page().id, .bus = label->id, .symbol = symbol, .start = start->number});
        if (!done.problem.isEmpty()) {
            spdlog::error("demo: {}", done.problem.toStdString());
        }
    }
    void supply(const char* symbol, const QString& name, Point at) {
        board::addSupply(m_design, page().id, {at}, name, *electrical::standardSymbols().find(QLatin1String(symbol)));
    }
    // Of a chip: beside it, with a wire to its pin.
    void feed(const char* symbol, const QString& name, const QString& reference, const QString& pinName, int across, int up) {
        const Point from = pin(reference, pinName), corner = from + on(across, 0), to = corner + on(0, up);
        wire({from, corner, to});
        supply(symbol, name, to);
    }

private:
    QUuid symbolOf(const QString& reference) {
        for (const electrical::PlacedSymbol& s : page().symbols) {
            if (board::component(m_design.circuit, s.part)->reference == reference) {
                return s.id;
            }
        }
        return {};
    }
    void put(const QString& symbol, const QString& reference, const QString& value, Point at, int turns = 0) {
        board::Component c{.id = QUuid::createUuid(), .reference = reference, .value = value, .symbol = symbol};
        page().symbols.append({QUuid::createUuid(), c.id, 1, {at, turns}});
        m_design.circuit.components.append(std::move(c));
    }

    board::Design& m_design;
    int m_page = 0;
};

void drawSensorBoard(board::Design& design) {
    design.drafting.title.push_back({QStringLiteral("Title"), QStringLiteral("Sensor Board")});
    Draft d(design);
    const QStringList data{"D0", "D1", "D2", "D3", "D4", "D5", "D6", "D7"};
    const QString allData = QStringLiteral("D[0..7]");

    d.page().name = QStringLiteral("Controller");
    d.chip("U1", "Controller", {"VDD", "", "SDA", "SCL", "TX", "RX", "RESET", "", "VSS"}, data + QStringList{"WR", "RD"}, on(70, 64));
    d.bus(allData, on(92, 56), on(92, 80));
    d.join(allData, "U1", "D0");
    for (const char* name : {"SDA", "SCL", "TX", "RX", "RESET"}) {
        d.lead("U1", QLatin1String(name), -6, QLatin1String(name));
    }
    d.lead("U1", "WR", 6, "WR");
    d.lead("U1", "RD", 6, "RD");
    d.feed("supply", "3V3", "U1", "VDD", -3, 2);
    d.feed("ground", "GND", "U1", "VSS", -3, -2);
    d.part("connector-04", "J1", "Serial", on(126, 62));
    d.lead("J1", "2", -6, "TX");
    d.lead("J1", "3", -6, "RX");
    d.part("resistor", "R1", "10k", on(30, 90), 1);
    d.wire({d.pin("R1", "1"), d.pin("R1", "1") + on(0, -2)});
    d.label("RESET", d.pin("R1", "1") + on(0, -2));
    d.supply("supply", "3V3", d.pin("R1", "2"));

    d.next("Memory");
    d.chip("U2", "Memory", data + QStringList{"WR", "RD"}, {"VCC", "", "", "", "", "", "", "", "", "GND"}, on(100, 64));
    d.bus(allData, on(78, 56), on(78, 80));
    d.join(allData, "U2", "D0");
    d.lead("U2", "WR", -6, "WR");
    d.lead("U2", "RD", -6, "RD");
    d.feed("supply", "3V3", "U2", "VCC", 3, 2);
    d.feed("ground", "GND", "U2", "GND", 3, -2);
    d.chip("U3", "Clock", {"SDA", "SCL", "GND"}, {"VCC", "", "ALARM"}, on(48, 60));
    d.lead("U3", "SDA", -6, "SDA");
    d.lead("U3", "SCL", -6, "SCL");
    d.feed("ground", "GND", "U3", "GND", -3, -2);
    d.feed("supply", "3V3", "U3", "VCC", 3, 2);

    d.next("Sensors");
    d.chip("U4", "Temperature", {"SDA", "SCL", "GND"}, {"VCC", "", "ALARM"}, on(40, 84));
    d.chip("U5", "Converter", {"SDA", "SCL", "GND"}, {"VCC", "IN1", "IN2"}, on(40, 56));
    for (const char* chip : {"U4", "U5"}) {
        d.lead(QLatin1String(chip), "SDA", -6, "SDA");
        d.lead(QLatin1String(chip), "SCL", -6, "SCL");
        d.feed("ground", "GND", QLatin1String(chip), "GND", -3, -2);
        d.feed("supply", "3V3", QLatin1String(chip), "VCC", 3, 2);
    }
    const board::Block channel{QUuid::createUuid(), QStringLiteral("Channel")};
    design.circuit.blocks.append(channel);
    d.part("connector-04", "J2", "Probes", on(126, 57));
    for (const bool upper : {true, false}) {
        const Point at = upper ? on(78, 62) : on(78, 44);
        d.page().uses.append({QUuid::createUuid(), channel.id, upper ? QStringLiteral("Left") : QStringLiteral("Right"), at, on(18, 10), {{"OUT", on(0, 5)}, {"IN", on(18, 5)}}});
        const Point out = at + on(0, 5), in = at + on(18, 5), to = d.pin("U5", upper ? "IN1" : "IN2"), probe = d.pin("J2", upper ? "2" : "3");
        d.wire({out, {on(upper ? 60 : 56, 0).x, out.y}, {on(upper ? 60 : 56, 0).x, to.y}, to});
        d.wire({in, {on(upper ? 106 : 108, 0).x, in.y}, {on(upper ? 106 : 108, 0).x, probe.y}, probe});
    }

    d.next("Channel");
    d.page().block = channel.id;
    d.part("resistor", "R2", "1k", on(58, 64));
    d.part("resistor", "R3", "100k", on(84, 64));
    d.part("capacitor", "C1", "100n", on(71, 54), 1);
    d.wire({d.pin("R2", "2"), d.pin("R3", "1")});
    d.wire({{on(71, 0).x, d.pin("R2", "2").y}, {on(71, 0).x, std::max(d.pin("C1", "1").y, d.pin("C1", "2").y)}});
    d.supply("ground", "GND", {on(71, 0).x, std::min(d.pin("C1", "1").y, d.pin("C1", "2").y)});
    d.lead("R2", "1", -8, "OUT", true);
    d.lead("R3", "2", 8, "IN", true);

    board::addTablePages(design);
    design.circuit.pages.back().name = QStringLiteral("Parts");
}

void doubleClick(QWidget* canvas, QPointF at) {
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease}) {
        const bool down = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick;
        QMouseEvent e(type, at, canvas->mapToGlobal(at), Qt::LeftButton, down ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &e);
    }
}

} // namespace

void MainWindow::runOutputDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    const auto shows = [&](const char* what) { return demo.endsWith(QLatin1String(what)); };
    const auto page = [&](int number) { return d->circuit().pages.at(number).id; };

    if (shows("-many")) {
        d->transact(QStringLiteral("Many"), [](board::Design& design) {
            drawSensorBoard(design);
            const board::Design first = design;
            while (design.circuit.pages.size() < 100) { // the three pages with chips again and again
                const int from = static_cast<int>(design.circuit.pages.size()) % 3;
                const board::Page& source = first.circuit.pages.at(from);
                const QUuid to = board::addPage(design, QStringLiteral("%1 %2").arg(source.name).arg(design.circuit.pages.size() + 1));
                board::pasteCircuit(design, to, board::excerpt(first, source.id, electrical::idsOn(source)), {});
            }
            return true;
        });
        const auto folder = std::make_shared<QTemporaryDir>();
        // Turns while the window is alive; the longest pause between two is how long it was not.
        struct Pulse {
            QElapsedTimer since;
            qint64 longest = 0;
        };
        const auto pulse = std::make_shared<Pulse>();
        auto* beat = new QTimer(this);
        connect(beat, &QTimer::timeout, this, [pulse] { pulse->longest = std::max(pulse->longest, pulse->since.restart()); });
        QTimer::singleShot(0, this, [=, this] {
            const drawing::SheetSet sheets = board::sheetsFor(d->design(), d->title(), {{}, true});
            QElapsedTimer clock;
            clock.start();
            pulse->since.start();
            beat->start(5);
            writeBoardPages(sheets, folder->filePath(QStringLiteral("many.pdf")));
            beat->stop();
            spdlog::info("demo {}: {} pages in {} ms, {} KiB; the window was busy for {} ms at most", demo.toStdString(), sheets.names.size(), clock.elapsed(),
                         QFileInfo(folder->filePath(QStringLiteral("many.pdf"))).size() / 1024, pulse->longest);
        });
        return;
    }

    d->transact(QStringLiteral("Sensor Board"), [](board::Design& design) {
        drawSensorBoard(design);
        return true;
    });
    for (const board::Finding& f : d->drawn().findings) {
        spdlog::warn("demo {}: {}", demo.toStdString(), f.text.toStdString());
    }
    SchematicView* view = m_activeView->board()->schematic();
    if (shows("-paste")) {
        const board::Page& sensors = d->circuit().pages.at(2);
        QSet<QUuid> chosen;
        for (const electrical::PlacedSymbol& s : sensors.symbols) {
            if (board::component(d->circuit(), s.part)->reference == QLatin1String("U5")) {
                chosen.insert(s.id);
            }
        }
        view->showPage(sensors.id);
        chosen = board::withWires(d->design(), sensors, chosen);
        view->setSelection({chosen.begin(), chosen.end()});
        copyFromBoard(false);
        board::BoardDocument* other = newBoard();
        other->transact(QStringLiteral("Logger"), [](board::Design& design) {
            design.drafting.title.push_back({QStringLiteral("Title"), QStringLiteral("Data Logger")});
            Draft logger(design);
            logger.page().name = QStringLiteral("Logger");
            logger.chip("U5", "Processor", {"VDD", "", "SDA", "SCL", "", "VSS"}, {"P1", "P2", "P3", "P4", "P5", "P6"}, on(44, 66));
            logger.lead("U5", "SDA", -6, "SDA");
            logger.lead("U5", "SCL", -6, "SCL");
            logger.feed("supply", "3V3", "U5", "VDD", -3, 2);
            logger.feed("ground", "GND", "U5", "VSS", -3, -2);
            return true;
        });
        pasteOnBoard();
        SchematicView* there = m_activeView->board()->schematic();
        there->fit();
        QApplication::processEvents();
        if (auto* paste = dynamic_cast<PlaceCommand*>(m_command.get())) {
            const QPointF at = there->toPixel(mm(on(98, 66)));
            QMouseEvent e(QEvent::MouseMove, at, there->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(there, &e);
            paste->turn(0);
        }
        return;
    }
    if (shows("-export") || shows("-print")) {
        const bool print = shows("-print");
        QTimer::singleShot(0, this, [this, print] { print ? printPages() : exportPages(); });
        QTimer::singleShot(200, this, [this, print] {
            if (auto* dialog = findChild<PagesDialog*>()) {
                dialog->choose(print ? QStringLiteral("1-3") : QStringLiteral("1-5"), !print);
                if (print) {
                    dialog->setPaper(1); // A4
                }
                dialog->look(2);
            }
        });
        return;
    }
    view->showPage(page(shows("-follow") ? 0 : 2));
    view->fit();
    QApplication::processEvents();
    if (shows("-follow")) {
        for (const board::PageMark& mark : board::SignalPlaces(d->design()).marksOn(0)) {
            if (mark.to && mark.text.text.startsWith(QLatin1String("/2")) && std::ranges::find(d->circuit().pages.at(0).labels, mark.owner, &electrical::Label::id)->text == QLatin1String("SDA")) {
                view->lookAt(mark.text.box().middle(), 3.0 * view->zoom()); // it is shown as large there
                doubleClick(view, view->toPixel(mark.text.box().middle()));
                break;
            }
        }
        spdlog::info("demo {}: page {} is shown", demo.toStdString(), board::pageAt(d->circuit(), view->page()) + 1);
    }
    if (const QString folder = qEnvironmentVariable("BL_DEMO_FILES"); shows("-file") && !folder.isEmpty()) {
        QString error;
        const QStringList files = board::exportPages(d->design(), d->title(), folder + QStringLiteral("/schematic-output.pdf"), {{}, true}, &error);
        spdlog::info("demo {}: {} {}", demo.toStdString(), files.join(QLatin1Char(' ')).toStdString(), error.toStdString());
    }
}

} // namespace bl::ui
