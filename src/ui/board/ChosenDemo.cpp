// What is chosen on a board, in all its views: --smoke-demo cross-selection picks things in each of them, looks whether the others
// show them, and writes into the log what did not do what it should; it ends in the layout with a net. -circuit: a pin on its page.
// -solid: a net and a pin in 3D. -find: the line to find things. -assembly: from a part in an assembly to its page.

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "bench/ChosenFixture.h"
#include "board/BoardDocument.h"
#include "board/Mounted.h"
#include "board/SolidBoard.h"
#include "core/Settings.h"
#include "python/Host.h"
#include "render/OcctViewer.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardSurface.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/ChoiceLink.h"
#include "ui/board/FindBar.h"
#include "ui/board/LayoutView.h"
#include "ui/board/PartsDialog.h"
#include "ui/board/SchematicView.h"
#include "ui/board/SolidPage.h"
#include "ui/electrical/TableGrid.h"

#include <QAction>
#include <QApplication>
#include <QMouseEvent>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

using namespace board;

void click(QWidget* view, const QPointF& at) {
    for (const auto& [type, button, down] : {std::tuple(QEvent::MouseMove, Qt::NoButton, Qt::NoButton), {QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton},
                                             {QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton}}) {
        QMouseEvent e(type, at, view->mapToGlobal(at), button, down, Qt::NoModifier);
        QApplication::sendEvent(view, &e);
        QApplication::processEvents();
    }
}

drawing::P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

} // namespace

void MainWindow::runChosenDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    const Following before = following(); // put back at the end
    setFollowing(Following::Light);
    const auto is = [&](const char* ending) { return demo.endsWith(QLatin1String(ending)); };
    BoardDocument* d = newBoard();
    d->transact(tr("Example"), [](Design& design) {
        design = bench::chosenBoard();
        return true;
    });
    QApplication::processEvents();
    BoardPage* page = m_activeView->board();
    SchematicView* circuit = page->schematic();
    LayoutView* layout = page->layout();
    layout->changeLook([](Look& look) { // and not as the last demo left it
        board::show(LayoutPreset::All, look);
        look.fromBelow = false;
    });
    const Design& now = d->design();
    const auto idOf = [&](const char* reference) { return bench::partCalled(now, reference).id; };
    const auto pageOf = [&](const char* name) -> const Page& { return *std::ranges::find(now.circuit.pages, QLatin1String(name), &Page::name); };
    const auto symbolOf = [&](const char* reference) {
        for (const Page& p : now.circuit.pages) {
            for (const auto& s : p.symbols) {
                if (s.part == idOf(reference)) return s;
            }
        }
        return electrical::PlacedSymbol{};
    };
    const auto placed = [&](const char* name) { return *std::ranges::find_if(now.layout.placements, [&](const Placement& p) { return referenceOf(now, p) == QLatin1String(name); }); };
    const auto pinAt = [&](const char* reference) { // in the middle of the line of its first pin
        const electrical::Pin& pin = now.symbols->pins(QStringLiteral("resistor"), 1).front();
        return symbolOf(reference).pose.apply(pin.at + Point{pin.length / 2, 0});
    };
    const QUuid signal = bench::netCalled(now, "SIGNAL");
    const auto run = [this](const char* id) {
        m_registry->action(QString::fromLatin1(id))->trigger();
        QApplication::processEvents();
    };
    const auto chosen = [&] { return nameOf(now, d->choice().chosen()).toStdString(); };
    int steps = 0, wrong = 0;
    const auto expect = [&](bool right, const char* what) {
        QApplication::processEvents();
        ++steps;
        if (!right) {
            ++wrong;
            spdlog::error("demo cross-selection: {} (chosen: {})", what, chosen());
        }
    };
    const auto solid = [&] {
        if (!page->showsSolid()) {
            run("board.solid");
            page->solidPage()->view()->viewer()->timeFrames(1, 0.0);
        }
        return page->solidPage();
    };
    const auto isLit = [&](const QUuid& id) { // in the layout
        const Scene& scene = layout->layout().layout().scene();
        const auto shapes = scene.of(id);
        return !shapes.empty() && (scene.marksOf(shapes.front()) & Lit);
    };
    const auto pixelOf = [&](Point at, double z) { return page->solidPage()->view()->viewer()->toWidget(gp_Pnt(planar::toMm(at.x), planar::toMm(at.y), z)); };

    if (is("-find")) {
        page->showLayout(true);
        QApplication::processEvents();
        run("board.find");
        page->findBar()->look(QStringLiteral("SIGNAL"));
        QApplication::processEvents();
        return;
    }
    if (is("-assembly")) {
        static const QTemporaryDir folder; // removed when the app closes
        const QString card = folder.filePath(QStringLiteral("card.blpcb")), file = folder.filePath(QStringLiteral("rack.blasm"));
        QString error;
        assembly::AssemblyModel model;
        assembly::PartCache cache;
        if (!python::writeDocument(*d, card, &error)) {
            spdlog::error("demo cross-selection: {}", error.toStdString());
            return;
        }
        for (const double z : {0.0, 30.0}) { // the same board twice
            assembly::Component c;
            c.file = card;
            c.name = assembly::componentName(model, card);
            c.placement.position = gp_XYZ(0, 0, z);
            c.fixed = true;
            model.components.push_back(c);
        }
        assembly::rebuild(model, cache, folder.path());
        if (!assembly::saveAssembly(model, file, &error)) {
            spdlog::error("demo cross-selection: {}", error.toStdString());
            return;
        }
        openFile(file);
        QApplication::processEvents();
        DocumentView* rack = m_activeView;
        rack->viewer()->timeFrames(1, 0.0);
        rack->viewer()->fitAll();
        rack->viewer()->timeFrames(1, 0.0);
        const gp_Pnt top(planar::toMm(placed("R6").place.at.x), planar::toMm(placed("R6").place.at.y), 30 + planar::toMm(now.layout.stack.thickness()) + 0.5);
        click(rack->viewer(), rack->viewer()->toWidget(top));
        expect(mountedPick() && mountedPick()->part.component == idOf("R6"), "a part of the board is not recognised in the assembly");
        expect(d->choice().chosen().parts == QSet<PinRef>{{{}, idOf("R6"), {}}}, "the open board does not know of it");
        run("board.goto.circuit");
        expect(activeBoard() == d && circuit->isVisible() && circuit->page() == pageOf("Output").id && circuit->selection() == QList<QUuid>{symbolOf("R6").id},
               "its page does not come up");
        spdlog::info("demo cross-selection: {} steps, {} wrong", steps, wrong);
        setFollowing(before);
        return;
    }

    // --- picked on a page ---------------------------------------------------------------------------
    circuit->showPage(pageOf("Input").id);
    const auto onPage = [&](Point at) { click(circuit, circuit->toPixel(mm(at))); };
    onPage(symbolOf("R1").pose.at);
    expect(circuit->selection() == QList<QUuid>{symbolOf("R1").id} && chosen() == "R1", "a click on a symbol does not choose its part");
    onPage(pinAt("R2"));
    expect(chosen() == "R2.1   SIGNAL", "a click on a pin does not choose it with its net");
    if (is("-circuit")) {
        return;
    }
    page->showLayout(true);
    expect(layout->selection().isEmpty() && layout->layout().pins.size() == 1, "the layout does not show the pin");
    page->showLayout(false);
    const auto& line = pageOf("Input").lines.front();
    onPage({(line.from.x + line.to.x) / 2, line.from.y});
    expect(d->choice().chosen().nets == QSet<QUuid>{signal}, "a click on a wire does not choose its net");
    expect(m_boardTree->net() == signal, "the tree does not mark the net");
    solid();
    expect(page->solidPage()->isLit(), "the board in 3D does not show the net");

    // --- picked in the layout -----------------------------------------------------------------------
    page->showLayout(true);
    QApplication::processEvents();
    layout->fit();
    const auto onPart = [&](const char* name) { // where no track lies over it
        const Placement part = placed(name);
        for (int i = 0; i < 441; ++i) {
            const Point at = part.place.at + Point{(i % 21 - 10) * 100'000, (i / 21 - 10) * 100'000};
            if (layout->hitAt(layout->toPixel(mm(at))).annotation == part.id && board::chosenPad(layout->layout().layout(), part.id, at, 300'000, layout->layout().look()).isEmpty()) {
                click(layout, layout->toPixel(mm(at)));
                return;
            }
        }
    };
    onPart("R6");
    expect(chosen() == "R6", "a click on a part in the layout does not choose it");
    page->showLayout(false);
    expect(circuit->page() == pageOf("Input").id && circuit->selection().isEmpty() && circuit->shownPage().told().contains(QLatin1String("Output")),
           "the page does not say where the part is");
    setFollowing(Following::Bring);
    page->showLayout(true);
    onPart("Left/R4");
    expect(chosen() == "Left/R4", "a part in a block is not chosen with its box");
    page->showLayout(false);
    expect(circuit->page() == pageOf("Half").id && circuit->shownPage().shows().symbols.size() == 1, "the page of the block does not come up");
    setFollowing(Following::Off);
    page->showLayout(true);
    onPart("R1");
    page->showLayout(false);
    expect(!circuit->shownPage().isFollowing(), "the page follows although that is switched off");
    setFollowing(Following::Light);
    expect(circuit->shownPage().isFollowing(), "the page does not follow when that is switched on again");

    // --- picked in 3D -------------------------------------------------------------------------------
    render::OcctViewer* viewer = solid()->view()->viewer();
    viewer->setStandardView(render::StandardView::Front); // from above, as the plate lies in this plane
    viewer->timeFrames(1, 0.0);
    const double top = planar::toMm(now.layout.stack.thickness());
    click(viewer, pixelOf(placed("R2").place.at, top + 0.5));
    viewer->timeFrames(1, 0.0);
    expect(d->choice().chosen().parts == QSet<PinRef>{{{}, idOf("R2"), {}}}, "a click on a part in 3D does not choose it");
    page->showLayout(true);
    expect(isLit(placed("R2").id) && layout->selection().isEmpty(), "the layout does not light up the part picked in 3D");
    std::optional<Point> bare; // on a track of the net, with no part over it
    for (const Track* t : now.layout.tracks.sorted()) {
        const Point middle{(t->from.x + t->to.x) / 2, (t->from.y + t->to.y) / 2};
        const bool isCovered = std::ranges::any_of(now.layout.placements, [&](const Placement& p) {
            const Point way = p.place.at - middle;
            return std::hypot(double(way.x), double(way.y)) < 2.5 * planar::kPerMm;
        });
        if (t->net == signal && !t->layer.bottom && !isCovered) {
            bare = middle;
        }
    }
    solid();
    if (bare) {
        click(viewer, pixelOf(*bare, top));
        viewer->timeFrames(1, 0.0);
        expect(d->choice().chosen().nets == QSet<QUuid>{signal}, "a click on copper in 3D does not choose its net");
    }
    expect(bare.has_value(), "the example has no bare track");

    // --- going there --------------------------------------------------------------------------------
    d->choice().set({.pins = {{{}, idOf("R6"), QStringLiteral("2")}}});
    run("board.goto.circuit");
    expect(circuit->isVisible() && circuit->page() == pageOf("Output").id && circuit->shownPage().shows().pins.size() == 1, "Go to Circuit does not show the pin");
    run("board.goto.layout");
    expect(layout->isVisible() && layout->layout().pins.size() == 1, "Go to Layout does not show the pin");
    run("board.goto.solid");
    expect(page->showsSolid() && page->solidPage()->isLit(), "Go to Board in 3D does not show the pin");
    d->choice().set({.parts = {{{}, idOf("R3"), {}}}});
    run("board.goto.layout");
    expect(layout->isVisible() && layout->selection().isEmpty() && statusBar()->currentMessage().startsWith(QLatin1String("R3")), "nothing says that a part is not on the board yet");
    QTimer::singleShot(200, this, [&] {
        auto* dialog = qobject_cast<PartsDialog*>(QApplication::activeModalWidget());
        expect(dialog && dialog->table()->chosenRows().size() == 1, "the parts list does not open at the part");
        if (dialog) {
            dialog->reject();
        }
    });
    run("board.goto.list");

    // --- changes, undo, and finding -----------------------------------------------------------------
    d->choice().set({.parts = {{{}, idOf("R1"), {}}}});
    page->bringUp(d->choice().chosen());
    expect(layout->selection() == QList<QUuid>{placed("R1").id}, "the part is not selected where one goes to it");
    d->transact(tr("Move"), [&](Design& next) { return next.layout.placements.edit(placed("R1").id, [](Placement& p) { p.place.at.x += planar::kPerMm; }); });
    expect(chosen() == "R1" && layout->selection().size() == 1, "a change lets go of what is chosen");
    run("edit.undo");
    expect(chosen() == "R1", "undo lets go of what is chosen");
    run("board.find");
    page->findBar()->look(QStringLiteral("470R"));
    expect(page->findBar()->count() == 4, "not all parts with a value are found");
    const std::string first = chosen();
    page->findBar()->step(1);
    expect(chosen() != first && layout->selection().size() == 1, "the next one found is not shown");
    page->findBar()->look(QStringLiteral("SIGNAL"));
    expect(d->choice().chosen().nets == QSet<QUuid>{signal}, "a net is not found");
    emit page->findBar()->closed();
    expect(!page->findBar()->isVisible(), "the line to find things does not close");
    expect(layout->findChildren<BoardSurface*>().size() <= 1, "the layout is drawn twice");

    setFollowing(before);
    spdlog::info("demo cross-selection: {} steps, {} wrong", steps, wrong);
    if (is("-solid")) {
        d->choice().set({.pins = {{{}, idOf("R2"), QStringLiteral("1")}}, .nets = {signal}});
        run("board.goto.solid");
        lookAtBoard(*viewer);
        return;
    }
    d->choice().set({.pins = {{{}, idOf("R2"), QStringLiteral("1")}}, .nets = {signal}});
    run("board.goto.layout");
}

} // namespace bl::ui
