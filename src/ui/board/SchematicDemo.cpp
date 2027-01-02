// Placing components on a page: --smoke-demo schematic-place. -edit: some are selected, one is turned and one is mirrored, with
// the American symbols. -component: with the dialog of one open. -many: 200 symbols, and how long a step of dragging one of them takes.

#include "board/BoardDocument.h"
#include "board/PageEdit.h"
#include "core/Settings.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/PlaceCommand.h"
#include "ui/board/WireCommand.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

void mouse(QWidget* canvas, QEvent::Type type, QPointF at, Qt::MouseButtons down) {
    const bool move = type == QEvent::MouseMove;
    QMouseEvent e(type, at, canvas->mapToGlobal(at), move ? Qt::NoButton : Qt::LeftButton, down, Qt::NoModifier);
    QApplication::sendEvent(canvas, &e);
}

PickedPart picked(const char* symbol, const char* value) {
    const board::FoundPart found = *board::Libraries::global().find(electrical::standardSymbols().find(QLatin1String(symbol))->title);
    return {.key = {}, .whole = found.library->whole(*found.part), .value = QLatin1String(value)};
}

} // namespace

void MainWindow::runSchematicDemo(const QString& demo) {
    if (demo.startsWith(QLatin1String("schematic-nets"))) {
        runNetDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("schematic-check"))) {
        runCheckDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("schematic-output"))) {
        runOutputDemo(demo);
        return;
    }
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    SchematicView* view = m_activeView->board()->schematic();
    const auto place = [&](const char* symbol, const char* value, std::initializer_list<drawing::P2> places, int turns = 0) {
        auto command = std::make_unique<PlaceCommand>(*this, picked(symbol, value), [] {});
        PlaceCommand* running = command.get();
        startCommand(std::move(command));
        running->turn(turns);
        for (const drawing::P2 at : places) {
            running->put(at);
        }
        return running;
    };
    if (demo == QLatin1String("schematic-wires")) {
        place("resistor", "10k", {{70, 180}, {210, 145}, {140, 90}});
        finishCommand(true);
        auto tool = std::make_unique<WireCommand>(*this);
        auto* wire = tool.get();
        startCommand(std::move(tool));
        const auto symbols = d->circuit().pages.front().symbols;
        const auto pins = d->design().symbols->pins(QStringLiteral("resistor"), 1);
        const auto click = [&](int i, int j) {
            const auto p = symbols[i].pose.apply(pins[j].at);
            wire->sheetClicked({.at = {planar::toMm(p.x), planar::toMm(p.y)}});
        };
        click(0, 1);
        click(1, 0);
        click(2, 0);
        wire->sheetClicked({.at = {120, planar::toMm(symbols.front().pose.at.y)}});
        view->fit();
        spdlog::info("demo schematic-wires: {} pieces, {} nets, {} connected pins", d->circuit().pages.front().lines.size(),
                     d->circuit().nets.size(), d->circuit().nets.value(0).pins.size());
        return;
    }
    if (demo.endsWith(QLatin1String("-many"))) {
        PlaceCommand* running = place("resistor", "10k", {});
        for (int i = 0; i < 200; ++i) {
            running->put({30.0 + 18.0 * (i % 20), 60.0 + 20.0 * (i / 20)});
        }
        finishCommand(true);
        view->fit();
        QApplication::processEvents();
        const QPointF from = view->toPixel({30.48, 60.96});
        mouse(view, QEvent::MouseMove, from, Qt::NoButton);
        mouse(view, QEvent::MouseButtonPress, from, Qt::LeftButton);
        QElapsedTimer clock;
        clock.start();
        double slowest = 0.0;
        for (int i = 1; i <= 120; ++i) {
            const double before = clock.nsecsElapsed() / 1e6;
            mouse(view, QEvent::MouseMove, from + QPointF(2.0 * i, -1.0 * i), Qt::LeftButton);
            QApplication::processEvents();
            slowest = std::max(slowest, clock.nsecsElapsed() / 1e6 - before);
        }
        const double all = clock.nsecsElapsed() / 1e6;
        mouse(view, QEvent::MouseButtonRelease, from + QPointF(240, -120), Qt::NoButton);
        const planar::Point now = d->circuit().pages.front().symbols.front().pose.at;
        spdlog::info("demo {}: a step of dragging one of {} symbols takes {:.1f} ms, the slowest {:.1f} ms; it is at {:.2f}, {:.2f} now", demo.toStdString(),
                     d->circuit().pages.front().symbols.size(), all / 120.0, slowest, planar::toMm(now.x), planar::toMm(now.y));
        return;
    }
    place("connector-04", "Power", {{45, 200}});
    place("regulator", "LDO33", {{120, 210}});
    place("capacitor", "10u", {{85, 190}, {155, 190}}, 1);
    place("opamp-dual", "", {{230, 200}, {230, 150}, {290, 200}});
    place("transistor-npn", "", {{120, 120}});
    place("led", "green", {{170, 120}});
    PlaceCommand* last = place("resistor", "4k7", {{80, 120}, {200, 120}, {330, 160}});
    if (demo.endsWith(QLatin1String("-edit"))) {
        finishCommand(true);
        const QUuid page = view->page();
        const auto symbols = d->circuit().pages.front().symbols;
        d->transact(tr("Turn"), [&](board::Design& design) {
            design.drafting.symbols = electrical::SymbolStyle::Ansi;
            design.drafting.title.push_back({QStringLiteral("Title"), QStringLiteral("Bench Supply")});
            board::transform(design, page, {symbols.back().id}, electrical::about(symbols.back().pose.at, 1, false));
            return board::transform(design, page, {symbols[4].id}, electrical::about(symbols[4].pose.at, 0, true));
        });
        view->setSelection({symbols[1].id, electrical::textId(symbols.back().id, QStringLiteral("value"))});
        return;
    }
    if (demo.endsWith(QLatin1String("-component"))) {
        finishCommand(true);
        editOnBoard(d->circuit().components.at(1).id);
        return;
    }
    // The next one follows the pointer.
    last->turn();
    QApplication::processEvents(); // painted once, or no place has a pixel
    mouse(view, QEvent::MouseMove, view->toPixel({260, 110}), Qt::NoButton);
    spdlog::info("demo {}: {} components on {} pages", demo.toStdString(), d->circuit().components.size(), d->circuit().pages.size());
}

} // namespace bl::ui
