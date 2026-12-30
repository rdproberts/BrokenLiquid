// Names, supplies and buses on a page: --smoke-demo schematic-nets. A controller, a memory and an EEPROM are joined with the tools
// of the window, as a person would, and the label tool stands over a wire that has a name. -join: a bus about to be joined to the
// memory, the other way round. -supply, -mark and -wire: with that tool at work. -rename, -bus and
// -supplies: with that dialog open. -many: 3000 wires with names, and how long a
// step of the label tool takes, and a step of dragging one.

#include "board/BoardDocument.h"
#include "board/PageEdit.h"
#include "core/Settings.h"
#include "electrical/BusName.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/NetCommands.h"
#include "ui/board/NetDialog.h"
#include "ui/board/PlaceCommand.h"
#include "ui/board/WireCommand.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>

#include <spdlog/spdlog.h>

namespace bl::ui {

using planar::Point;

namespace {

constexpr double kStep = 2.54;

drawing::P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

void mouse(QWidget* canvas, QEvent::Type type, QPointF at, Qt::MouseButtons down) {
    QMouseEvent e(type, at, canvas->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, down, Qt::NoModifier);
    QApplication::sendEvent(canvas, &e);
}

// A box with pins on its sides, from the top or the left. An empty name leaves a place free.
PickedPart chip(const char* name, const QStringList& left, const QStringList& right, const QString& top, const QString& bottom) {
    using electrical::Pin;
    using electrical::Side;
    electrical::Symbol symbol{.name = QLatin1String(name), .title = QLatin1String(name), .prefix = QStringLiteral("U")};
    electrical::SymbolUnit unit;
    const int rows = static_cast<int>(std::max(left.size(), right.size()));
    const auto at = [](int x, int y) { return Point{x * electrical::kGrid, y * electrical::kGrid}; };
    const auto add = [&](const QString& pin, Point p, Side side) {
        if (!pin.isEmpty()) {
            unit.pins.append({.number = QString::number(unit.pins.size() + 1), .name = pin, .at = p, .side = side, .length = electrical::kGrid});
        }
    };
    for (int i = 0; i < left.size(); ++i) {
        add(left[i], at(-6, rows - 2 * i), Side::Left);
    }
    for (int i = 0; i < right.size(); ++i) {
        add(right[i], at(6, rows - 2 * i), Side::Right);
    }
    add(top, at(0, rows + 3), Side::Top);
    add(bottom, at(0, -rows - 1), Side::Bottom);
    const double x = 5 * kStep, y0 = -rows * kStep, y1 = (rows + 2) * kStep;
    unit.iec.push_back({drawing::Curve2::polyline({{-x, y0}, {x, y0}, {x, y1}, {-x, y1}, {-x, y0}})});
    unit.fields = {{"reference", {-x, y1 + 0.8}, drawing::TextAlign::Left}, {"value", {-x, y0 - 2.6}, drawing::TextAlign::Left}};
    symbol.units.append(unit);
    board::LibraryPart part;
    part.name = part.symbol = symbol.name;
    return {.key = {}, .whole = {.part = part, .symbol = std::make_shared<const electrical::Symbol>(symbol)}, .value = symbol.name};
}

} // namespace

void MainWindow::runNetDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    SchematicView* view = m_activeView->board()->schematic();
    using Kind = NameCommand::Kind;
    if (demo.endsWith(QLatin1String("-many"))) {
        d->transact(QStringLiteral("Many"), [&](board::Design& design) {
            board::Page& page = design.circuit.pages.front();
            for (int i = 0; i < 3000; ++i) {
                const Point at{(4 + 8 * (i % 20)) * electrical::kGrid, (4 + i / 20) * electrical::kGrid};
                page.lines.append({QUuid::createUuid(), at, at + Point{4 * electrical::kGrid, 0}});
                page.labels.append({.id = QUuid::createUuid(), .at = at, .text = QStringLiteral("N%1").arg(i / 2), .onPage = i % 4 < 2});
            }
            return true;
        });
        view->fit();
        QApplication::processEvents();
        const auto timed = [&](const char* what, const std::function<void(int)>& step) {
            QElapsedTimer clock;
            double all = 0.0, slowest = 0.0;
            for (int i = 1; i <= 100; ++i) {
                clock.start();
                step(i);
                QApplication::processEvents();
                const double took = static_cast<double>(clock.nsecsElapsed()) / 1e6;
                all += took;
                slowest = std::max(slowest, took);
            }
            spdlog::info("demo {}: {} takes {:.1f} ms a step, {:.1f} ms at most", demo.toStdString(), what, all / 100.0, slowest);
        };
        const auto label = d->circuit().pages.front().labels.at(1510);
        const QPointF from = view->toPixel(mm(label.at) + drawing::P2{1.0, 1.0});
        mouse(view, QEvent::MouseMove, from, Qt::NoButton);
        mouse(view, QEvent::MouseButtonPress, from, Qt::LeftButton);
        timed("dragging a name", [&](int i) { mouse(view, QEvent::MouseMove, from + QPointF(2.0 * i, -1.0 * i), Qt::LeftButton); });
        mouse(view, QEvent::MouseButtonRelease, from + QPointF(200, -100), Qt::NoButton);
        const auto now = d->circuit().pages.front().labels.at(1510).at;
        spdlog::info("demo {}: the name went from {:.2f}, {:.2f} to {:.2f}, {:.2f}", demo.toStdString(), mm(label.at).x, mm(label.at).y,
                     mm(now).x, mm(now).y);
        startCommand(std::make_unique<NameCommand>(*this, Kind::Label));
        auto* tool = static_cast<NameCommand*>(m_command.get());
        tool->setName(QStringLiteral("N7"));
        timed("the label tool", [&](int i) { tool->sheetMoved({.at = mm(label.at) + drawing::P2{kStep * 8 * (i % 10), kStep * (i / 10)}}); });
        return;
    }

    const auto place = [&](PickedPart part, drawing::P2 at) {
        auto command = std::make_unique<PlaceCommand>(*this, std::move(part), [] {});
        PlaceCommand* running = command.get();
        startCommand(std::move(command));
        running->put(at);
        finishCommand(true);
        return d->circuit().components.back().id;
    };
    const auto library = [](const char* symbol, const char* value) {
        const board::FoundPart found = *board::Libraries::global().find(electrical::standardSymbols().find(QLatin1String(symbol))->title);
        return PickedPart{.key = {}, .whole = found.library->whole(*found.part), .value = QLatin1String(value)};
    };
    const QStringList bits{"D0", "D1", "D2", "D3", "D4", "D5", "D6", "D7"};
    const QStringList left{"SDA", "SCL", "", "TX", "RX", "", "RESET", "BOOT"};
    const QUuid controller = place(chip("Controller", left, bits + QStringList{"WR", "RD"}, "VDD", "VSS"), {60 * kStep, 74 * kStep});
    const QStringList io{"IO7", "IO6", "IO5", "IO4", "IO3", "IO2", "IO1", "IO0"};
    const QUuid memory = place(chip("Memory", io + QStringList{"WE", "OE"}, {}, "VCC", "GND"), {100 * kStep, 74 * kStep});
    const QUuid eeprom = place(chip("EEPROM", {"SDA", "SCL", "WP"}, {"A0", "A1", "A2"}, "VCC", "GND"), {60 * kStep, 36 * kStep});
    const QUuid plug = place(library("connector-04", "Serial"), {118 * kStep, 38 * kStep});

    const auto pin = [&](const QUuid& component, const QString& name) { // by its name or its number
        const board::Page& page = d->circuit().pages.front();
        const auto pins = board::pinsIn(d->design());
        for (const electrical::PlacedSymbol& s : page.symbols) {
            for (const electrical::Pin& p : pins(s)) {
                if (s.part == component && (p.name == name || p.number == name)) {
                    return s.pose.apply(p.at);
                }
            }
        }
        spdlog::error("demo {}: there is no pin {}", demo.toStdString(), name.toStdString());
        return Point{};
    };
    const auto off = [](Point p, int x, int y = 0) { return p + Point{x * electrical::kGrid, y * electrical::kGrid}; };
    // As typed while the line is drawn: the letters go to the name.
    const auto line = [&](std::initializer_list<Point> points, const QString& name = {}, bool bus = false) {
        startCommand(std::make_unique<WireCommand>(*this, bus));
        auto* tool = static_cast<WireCommand*>(m_command.get());
        const Point last = *(points.end() - 1);
        for (const Point p : points) {
            if (p == last) {
                for (const QChar c : name) {
                    QKeyEvent key(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
                    QApplication::sendEvent(view, &key);
                }
                tool->sheetDoubleClicked({.at = mm(p)});
            } else {
                tool->sheetClicked({.at = mm(p)});
            }
        }
        finishCommand(true);
    };
    const auto join = [&](const char* bus, Point to, bool reversed = false, bool click = true) {
        startCommand(std::make_unique<BusJoinCommand>(*this));
        auto* tool = static_cast<BusJoinCommand*>(m_command.get());
        for (const electrical::Label& l : d->circuit().pages.front().labels) {
            if (l.text == QLatin1String(bus)) {
                tool->takeBus(l.id);
            }
        }
        tool->reverse(reversed);
        tool->sheetMoved({.at = mm(to)});
        if (click) {
            tool->sheetClicked({.at = mm(to)});
            finishCommand(true);
        }
    };
    const Point d0 = pin(controller, "D0"), d7 = pin(controller, "D7"), io7 = pin(memory, "IO7");
    const int half = static_cast<int>((io7.x - d0.x) / electrical::kGrid / 2);
    // The wire on that pin of the memory, with its name.
    const auto eraseLabelled = [&](const QString& name) {
        d->transact(QStringLiteral("Delete"), [&](board::Design& design) {
            board::Page& page = design.circuit.pages.front();
            const Point at = pin(memory, QStringLiteral("IO") + name.back());
            page.labels.removeIf([&](const electrical::Label& l) { return l.text == name && l.at.x > at.x - 6 * electrical::kGrid; });
            page.lines.removeIf([&](const electrical::Line& l) {
                return !l.bus && std::max(l.from.x, l.to.x) > at.x - half * electrical::kGrid &&
                       std::abs(std::max(l.from.y, l.to.y) - at.y) < electrical::kGrid;
            });
            return true;
        });
    };
    const auto names = [&](Kind kind, bool ground, std::initializer_list<std::pair<QString, Point>> all, bool onPage = false) {
        startCommand(std::make_unique<NameCommand>(*this, kind, ground));
        auto* tool = static_cast<NameCommand*>(m_command.get());
        for (const auto& [name, at] : all) {
            if (kind == Kind::Label) {
                tool->setName(name, onPage);
            }
            tool->put(at);
        }
        finishCommand(true);
    };

    line({off(d7, half, -1), off(d0, half, 2)}, QStringLiteral("D[0..7]"), true); // its name stands at the end, clear of the wires
    join("D[0..7]", d0);
    const bool joining = demo.endsWith(QLatin1String("-join"));
    if (!joining) {
        join("D[0..7]", io7); // D0 to IO0 and on, whatever their order on the chip is
    }
    const Point sda = pin(controller, "SDA"), wp = pin(eeprom, "WP");
    line({off(sda, -14, 4), off(Point{sda.x, wp.y}, -14, -3)}, QStringLiteral("I2C{SDA SCL}"), true);
    join("I2C{SDA SCL}", sda);
    join("I2C{SDA SCL}", pin(eeprom, "SDA"));
    line({pin(controller, "WR"), pin(memory, "WE")}, QStringLiteral("WR"));
    line({pin(controller, "RD"), pin(memory, "OE")});
    line({pin(controller, "TX"), off(pin(controller, "TX"), -4)}, QStringLiteral("TXD"));
    line({pin(controller, "RX"), off(pin(controller, "RX"), -4)}, QStringLiteral("RXD"));
    line({pin(controller, "RESET"), off(pin(controller, "RESET"), -4)}, QStringLiteral("RESET"));
    names(Kind::Label, false, {{QStringLiteral("WE"), off(pin(memory, "WE"), -2)}}, true); // a second name: a problem in the tree
    const Point plugged = pin(plug, "2");
    line({plugged, off(plugged, -4)}, QStringLiteral("TXD"));
    line({pin(plug, "3"), off(pin(plug, "3"), -4)}, QStringLiteral("RXD"));
    names(Kind::Supply, false, {{{}, pin(controller, "VDD")}, {{}, pin(memory, "VCC")}, {{}, pin(eeprom, "VCC")}, {{}, off(pin(plug, "1"), -2, 1)}});
    line({pin(plug, "1"), off(pin(plug, "1"), -2), off(pin(plug, "1"), -2, 1)});
    const Point a0 = pin(eeprom, "A0"), a2 = pin(eeprom, "A2");
    line({a0, off(a0, 3), off(Point{a0.x, a2.y}, 3, -1)});
    line({pin(eeprom, "A1"), off(pin(eeprom, "A1"), 3)});
    line({a2, off(a2, 3)});
    line({pin(plug, "4"), off(pin(plug, "4"), -2), off(pin(plug, "4"), -2, -1)});
    names(Kind::Supply, true, {{{}, pin(controller, "VSS")}, {{}, pin(memory, "GND")}, {{}, pin(eeprom, "GND")}, {{}, off(Point{a0.x, a2.y}, 3, -1)},
                               {{}, off(pin(plug, "4"), -2, -1)}});
    names(Kind::Mark, false, {{{}, pin(controller, "BOOT")}, {{}, wp}});
    view->fit(); // no events are taken here: the picture would be taken before all is there
    view->zoomBy(1.6);

    if (joining) {
        join("D[0..7]", io7, true, false);
    } else if (demo.endsWith(QLatin1String("-rename")) || demo.endsWith(QLatin1String("-bus"))) {
        const bool bus = demo.endsWith(QLatin1String("-bus"));
        QMetaObject::invokeMethod(qApp, [bus] {
            if (auto* dialog = qobject_cast<NetDialog*>(QApplication::activeModalWidget())) {
                dialog->type(bus ? QStringLiteral("DATA") : QStringLiteral("SERIAL_OUT"));
            }
        }, Qt::QueuedConnection);
        for (const electrical::Label& l : d->circuit().pages.front().labels) {
            if (l.text == (bus ? QStringLiteral("D[0..7]") : QStringLiteral("TXD"))) {
                editNetName(l.id);
                break;
            }
        }
    } else if (demo.endsWith(QLatin1String("-supplies"))) {
        SupplyDialog(d->design(), this).exec();
    } else if (demo.endsWith(QLatin1String("-supply")) || demo.endsWith(QLatin1String("-mark"))) {
        const bool mark = demo.endsWith(QLatin1String("-mark"));
        startCommand(std::make_unique<NameCommand>(*this, mark ? Kind::Mark : Kind::Supply));
        static_cast<NameCommand*>(m_command.get())->sheetMoved({.at = mm(mark ? pin(controller, "SDA") : off(pin(plug, "4"), -2, -1))});
    } else if (demo.endsWith(QLatin1String("-wire"))) { // out of the bus, to a pin that is free
        eraseLabelled(QStringLiteral("D3"));
        startCommand(std::make_unique<WireCommand>(*this));
        auto* tool = static_cast<WireCommand*>(m_command.get());
        tool->sheetClicked({.at = mm(off(pin(memory, "IO3"), -half))});
        tool->sheetMoved({.at = mm(pin(memory, "IO3"))});
    } else {
        startCommand(std::make_unique<NameCommand>(*this, Kind::Label));
        updateBoardCommands();
        auto* tool = static_cast<NameCommand*>(m_command.get());
        tool->setName(QStringLiteral("RXD"));
        tool->sheetMoved({.at = mm(off(plugged, -2))});
    }
    QStringList found;
    for (const board::Finding& finding : d->drawn().findings) {
        found << finding.text;
    }
    spdlog::info("demo {}: {} nets, {} names, problems: {}", demo.toStdString(), d->circuit().nets.size(), d->circuit().pages.front().labels.size(),
                 found.join(QStringLiteral(" / ")).toStdString());
}

} // namespace bl::ui
