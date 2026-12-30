// Copper areas on a small board: --smoke-demo copper-areas. Ground along the edge on both sides, the supply as a piece of its
// own on the top, with round corners and a hole cut out of it. -draw: while an area is drawn. -edit: while a corner is moved.
// -cut: a piece is cut out. -stale: filling is switched off, and a part has been moved. -weak: a pad has too few spokes.
// -below: the bottom. -tour: goes through all commands with the mouse, and writes into the log what did not do what it should.

#include "bench/LayoutFixture.h"
#include "board/Check.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/InteractiveCommand.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/CopperTools.h"
#include "ui/board/LayoutView.h"

#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace bl::ui {
namespace {

using board::Contour;
using board::CopperArea;
using board::Layer;
using board::LayerKind;
using planar::Length;
using planar::Point;

constexpr Length mm = planar::kPerMm;

void mouse(LayoutView* view, Point at, QEvent::Type type) {
    const QPointF pixel = view->toPixel({planar::toMm(at.x), planar::toMm(at.y)});
    const bool press = type == QEvent::MouseButtonPress;
    QMouseEvent e(type, pixel, view->mapToGlobal(pixel), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                  press ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view, &e);
}
void click(LayoutView* view, Point at) {
    for (const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) mouse(view, at, type);
}

void drag(LayoutView* view, Point from, Point to) {
    mouse(view, from, QEvent::MouseMove);
    mouse(view, from, QEvent::MouseButtonPress);
    mouse(view, {(from.x + to.x) / 2, (from.y + to.y) / 2}, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseButtonRelease);
}

// Four chips with six parts each, some of them with pins through the board, tracks that keep their distance, and a few
// vias of the ground.
board::Design exampleBoard() {
    board::Design d = bench::boardOf(28);
    bench::dress(d);
    d.layout.areas = {};
    d.layout.keepOuts = {};
    board::Footprint pins;
    pins.name = QStringLiteral("header-2");
    for (const int i : {0, 1}) {
        pins.pads << board::Pad{.number = QString::number(i + 1), .shape = i == 0 ? board::PadShape::Rectangle : board::PadShape::Circle,
                                .at = {i == 0 ? -1'270'000 : 1'270'000, 0}, .size = {1'700'000, 1'700'000}, .hole = board::Hole{1'000'000, 1'000'000}};
    }
    d.keep(pins);
    QUuid ground;
    for (const board::Net& net : std::as_const(d.circuit.nets)) {
        ground = net.name == QLatin1String("GND") ? net.id : ground;
    }
    int number = 0;
    for (board::Component& c : d.circuit.components) {
        if (c.footprint == QLatin1String("0603") && ++number % 4 == 2) c.footprint = pins.name;
    }
    QRandomGenerator random(5);
    board::Check check;
    check.follow(d);
    const auto put = [&](const QUuid& net, Layer layer, std::initializer_list<Point> way) {
        QList<board::Track> tracks;
        for (auto p = way.begin(); p + 1 != way.end(); ++p) {
            if (*p == p[1]) continue;
            tracks << board::Track{.id = bench::idOf(random), .net = net, .layer = layer, .width = 250'000, .from = *p, .to = p[1]};
            if (!check.of(tracks.last()).empty()) return false;
        }
        for (const board::Track& t : tracks) d.layout.tracks.put(t);
        check.follow(d);
        return true;
    };
    const board::Parts parts(d);
    QHash<QUuid, std::vector<board::PlacedPad>> pads;
    for (const board::Placement* p : d.layout.placements.sorted()) {
        for (const board::PlacedPad& pad : parts.pads(*p)) pads[pad.net].push_back(pad);
    }
    for (const board::Net& net : std::as_const(d.circuit.nets)) {
        const auto& of = pads[net.id];
        if (net.name == QLatin1String("GND") || net.name == QLatin1String("+3V3")) continue;
        for (std::size_t i = 1; i < of.size(); ++i) {
            const Point a = of[i - 1].pad.at, b = of[i].pad.at, way = b - a;
            const Length x = std::abs(way.x), y = std::abs(way.y), both = std::min(x, y);
            const Point slant{way.x < 0 ? -both : both, way.y < 0 ? -both : both};
            for (const Layer layer : {Layer{}, Layer{LayerKind::Copper, true}}) {
                const auto on = [&](const board::PlacedPad& pad) { return pad.pad.hole || pad.pad.bottom == layer.bottom; };
                if (on(of[i - 1]) && on(of[i]) &&
                    (put(net.id, layer, {a, a + slant, b}) || put(net.id, layer, {a, b - slant, b}) ||
                     put(net.id, layer, {a, {b.x, a.y}, b}))) {
                    break;
                }
            }
        }
    }
    planar::Bounds all;
    for (const board::Placement& p : d.layout.placements) all.add(p.place.at);
    for (Length y = all.low.y - 6 * mm; y <= all.high.y + 6 * mm; y += 12 * mm) {
        for (Length x = all.low.x - 6 * mm; x <= all.high.x + 6 * mm; x += 12 * mm) {
            const board::Via via{.id = bench::idOf(random), .net = ground, .at = {x, y}};
            if (check.of(via).empty()) d.layout.vias.put(via);
        }
    }
    return d;
}

// Tracks of another net round three sides of a pad of the ground, as near as they may be: where it is.
Point closeIn(board::BoardDocument& document, const QUuid& ground) {
    const board::Design& now = document.design();
    const board::Parts parts(now);
    board::Check check;
    check.follow(now);
    QRandomGenerator random(7);
    for (const board::Placement* p : now.layout.placements.sorted()) {
        const auto pads = parts.pads(*p);
        for (const board::PlacedPad& placed : pads) {
            const board::Pad& pad = placed.pad;
            if (placed.net != ground || pads.size() != 2 || pad.bottom || pad.hole) continue;
            const board::PlacedPad& other = pads[&placed == &pads[0] ? 1 : 0];
            const Point way = other.pad.at - pad.at;
            const double length = std::hypot(static_cast<double>(way.x), static_cast<double>(way.y));
            const auto from = [&](double along, double across) { // from the pad, along the part and across it, in mm
                const double x = static_cast<double>(way.x) / length, y = static_cast<double>(way.y) / length;
                return pad.at + Point{std::llround((x * along - y * across) * 1e6), std::llround((y * along + x * across) * 1e6)};
            };
            const Point corners[]{from(0.35, 0.85), from(-0.8, 0.85), from(-0.8, -0.85), from(0.35, -0.85)};
            QList<board::Track> tracks;
            for (int i = 0; i < 3; ++i) {
                tracks << board::Track{.id = bench::idOf(random), .net = other.net, .width = 250'000,
                                       .from = corners[i], .to = corners[i + 1]};
            }
            if (std::ranges::all_of(tracks, [&](const board::Track& t) { return check.of(t).empty(); })) {
                document.transact(QStringLiteral("Tracks"), [&](board::Design& d) {
                    for (const board::Track& t : tracks) d.layout.tracks.put(t);
                    return true;
                });
                return pad.at;
            }
        }
    }
    spdlog::error("demo copper: no pad has room for tracks round it");
    return {};
}

} // namespace

void MainWindow::runCopperDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    Settings::global().set("board.fill.auto", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    board::Design design = exampleBoard();
    QUuid ground, supply;
    for (const board::Net& net : std::as_const(design.circuit.nets)) {
        if (net.name == QLatin1String("GND")) ground = net.id;
        if (net.name == QLatin1String("+3V3")) supply = net.id;
    }
    QRandomGenerator random(9);
    const auto area = [&](const QUuid& net, Layer layer) {
        CopperArea a{.id = bench::idOf(random), .net = net, .layer = layer, .fromEdge = 500'000};
        return a;
    };
    design.layout.areas.put(area(ground, {}));
    design.layout.areas.put(area(ground, {LayerKind::Copper, true}));
    CopperArea piece = area(supply, {});
    piece.fromEdge.reset();
    piece.outline = {{8 * mm, 17 * mm}, {42 * mm, 17 * mm}, {42 * mm, 43 * mm}, {14 * mm, 43 * mm}, {8 * mm, 37 * mm}};
    piece.outline.bends.insert(1, {44 * mm, 30 * mm});
    piece.cuts = {Contour({{27 * mm, 27 * mm}, {33 * mm, 27 * mm}, {33 * mm, 33 * mm}, {27 * mm, 33 * mm}})};
    design.layout.areas.put(piece);
    d->transact(tr("Example"), [&](board::Design& now) {
        now = design;
        return true;
    });
    LayoutView* view = m_activeView->board()->layout();
    const bool below = demo.endsWith(QLatin1String("-below"));
    view->changeLook([&](board::Look& look) { // and not as the last demo left it
        board::show(below ? board::LayoutPreset::Bottom : board::LayoutPreset::Top, look);
        for (board::LayerLook& layer : look.layers) { // most of this board is not joined yet
            if (layer.layer == board::sceneLayer(board::Extra::OpenLines)) layer.visible = false;
        }
    });
    m_activeView->board()->showLayout(true);
    QApplication::processEvents();
    const auto filled = [&] { // at once, so that the picture never comes before the copper
        QElapsedTimer clock;
        clock.start();
        d->copper().fill();
        spdlog::info("demo copper: {} areas filled in {:.0f} ms", d->design().layout.areas.size(), static_cast<double>(clock.nsecsElapsed()) / 1e6);
        QApplication::processEvents();
    };
    filled();
    const auto run = [this](const char* id) {
        updateBoardCommands();
        m_registry->action(QString::fromLatin1(id))->trigger();
        QApplication::processEvents();
    };
    if (demo.endsWith(QLatin1String("-draw"))) {
        view->clearSelection();
        run("board.copper");
        for (const Point p : {Point{-6 * mm, -6 * mm}, {20 * mm, -6 * mm}, {20 * mm, 6 * mm}}) click(view, p);
        mouse(view, {6 * mm, 12 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-edit"))) {
        view->setSelection({piece.id});
        run("board.copper.edit");
        click(view, piece.outline[2]);
        mouse(view, {50 * mm, 48 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-cut"))) {
        view->setSelection({piece.id});
        run("board.copper.cut");
        for (const Point p : {Point{14 * mm, 21 * mm}, {22 * mm, 21 * mm}}) click(view, p);
        mouse(view, {22 * mm, 27 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-stale"))) {
        view->setFillsByItself(false);
        d->transact(tr("Move"), [&](board::Design& now) {
            const QUuid id = now.layout.placements.sorted().at(8)->id;
            return now.layout.placements.edit(id, [](board::Placement& p) { p.place.at.x += 3 * mm; });
        });
        d->copper().look();
        QApplication::processEvents();
        Settings::global().set("board.fill.auto", true);
    } else if (demo.endsWith(QLatin1String("-weak"))) {
        const Point pad = closeIn(*d, ground);
        filled();
        view->zoomBy(4.0);
        view->centreOn(pad);
    } else if (demo.endsWith(QLatin1String("-tour"))) {
        int steps = 0, wrong = 0;
        const auto expect = [&](bool isRight, const char* what) {
            QApplication::processEvents();
            ++steps;
            if (!isRight) {
                ++wrong;
                spdlog::error("demo copper: {}", what);
            }
        };
        const auto areas = [&] { return d->design().layout.areas.size(); };
        QUuid id;
        const auto now = [&] {
            const CopperArea* a = d->design().layout.areas.find(id);
            return a ? *a : CopperArea();
        };
        const auto choose = [this](const char* name, int index) {
            auto* box = m_panel->findChild<QComboBox*>(QString::fromLatin1(name));
            if (box) {
                box->setCurrentIndex(index);
                emit box->activated(index);
            }
            QApplication::processEvents();
        };

        view->clearSelection();
        run("board.copper");
        const std::array<Point, 4> corners{Point{-6 * mm, -6 * mm}, {20 * mm, -6 * mm}, {20 * mm, 6 * mm}, {-6 * mm, 6 * mm}};
        for (const Point p : corners) click(view, p);
        expect(m_command && m_command->enterPressed() && areas() == 4, "Enter does not make the area");
        expect(!m_command && view->selection().size() == 1, "the new area is not selected");
        id = view->selection().isEmpty() ? QUuid() : *view->selection().begin();
        expect(now().outline == Contour({corners[0], corners[1], corners[2], corners[3]}), "the area is not as it was drawn");

        QApplication::processEvents();
        QLineEdit* order = nullptr; // the last row of an area
        for (QLineEdit* edit : view->window()->findChild<QWidget*>(QStringLiteral("LayoutPanel"))->findChildren<QLineEdit*>()) {
            order = edit->isVisible() && edit->text() == QLatin1String("0") ? edit : order;
        }
        if (order) {
            order->setText(QStringLiteral("3"));
            order->setModified(true);
            emit order->editingFinished();
        }
        expect(now().order == 3, "the row for the order does not set it");

        run("board.copper.edit");
        click(view, corners[2]);
        click(view, {24 * mm, 8 * mm});
        expect(now().outline.value(2) == Point{24 * mm, 8 * mm}, "a corner does not go where it is clicked");
        drag(view, corners[0], {-8 * mm, -8 * mm});
        expect(now().outline.value(0) == Point{-8 * mm, -8 * mm}, "a corner is not dragged");
        const Point side = board::middleOf(now().outline, 3);
        drag(view, side, {-10 * mm, 0});
        expect(now().outline.size() == 5, "dragging a side adds no corner");
        choose("AreaMiddles", 1);
        drag(view, board::middleOf(now().outline, 1), {27 * mm, 0});
        expect(now().outline.bends.size() == 1, "a side is not bent");
        mouse(view, now().outline.value(4), QEvent::MouseMove);
        if (m_command) m_command->deletePressed();
        expect(now().outline.size() == 4 && now().outline.bends.size() == 1, "Delete does not take the corner away");
        if (m_command) m_command->undo();
        expect(now().outline.size() == 5, "the corner does not come back");
        if (m_command) m_command->redo();
        expect(now().outline.size() == 4, "the corner does not go again");
        finishCommand(false);

        view->setSelection({id});
        run("board.copper.cut");
        for (const Point p : {Point{-2 * mm, -4 * mm}, {4 * mm, -4 * mm}, {4 * mm, 2 * mm}, {-2 * mm, -4 * mm}}) click(view, p);
        QApplication::processEvents(); // the command ends when the click is over
        expect(!m_command && now().cuts.size() == 1 && now().cuts.value(0).size() == 3, "clicking the first corner does not cut the piece out");
        view->setSelection({id});
        run("board.copper.cut");
        for (const Point p : {Point{8 * mm, -4 * mm}, {12 * mm, -4 * mm}, {12 * mm, 2 * mm}}) click(view, p);
        finishCommand(true);
        expect(now().cuts.size() == 2, "OK does not cut the piece out");
        view->setSelection({id});
        run("board.copper.edit");
        click(view, {12 * mm, 2 * mm});
        for (QPushButton* button : m_panel->findChildren<QPushButton*>()) {
            if (button->text() == EditAreaCommand::tr("Remove Cut")) button->click();
        }
        expect(now().cuts.size() == 1, "a cut is not removed");
        finishCommand(false);

        view->setSelection({id});
        run("board.copper.copy");
        finishCommand(true);
        const auto copies = [&] {
            const CopperArea own = now();
            return std::ranges::count_if(d->design().layout.areas, [&](const CopperArea& a) {
                return a.id != id && a.layer.bottom && a.outline == own.outline && a.cuts == own.cuts && a.net == own.net;
            });
        };
        expect(areas() == 5 && copies() == 1, "there is no copy on the bottom");
        run("board.delete"); // the copy is selected
        expect(areas() == 4 && copies() == 0 && !now().id.isNull(), "the copy is not deleted");
        d->undo();
        expect(areas() == 5 && copies() == 1, "the copy does not come back");
        d->redo();

        view->clearSelection();
        run("board.copper");
        choose("AreaBoundary", 1);
        finishCommand(true);
        expect(areas() == 5 && view->selection().size() == 1 &&
                   d->design().layout.areas.find(*view->selection().begin())->fromEdge,
               "there is no area along the edge");
        run("board.delete");
        run("board.copper");
        for (const Point p : {Point{60 * mm, 60 * mm}, {68 * mm, 60 * mm}, {68 * mm, 68 * mm}}) click(view, p);
        run("board.measure");
        expect(areas() == 5, "a drawn area is lost when another command starts");
        finishCommand(false);
        d->undo();
        expect(areas() == 4, "undo leaves that area");

        QElapsedTimer clock;
        clock.start();
        while (!d->copper().isReady() && clock.elapsed() < 5000) QApplication::processEvents(QEventLoop::AllEvents, 20);
        expect(d->copper().isReady(), "the areas are not filled in the background");
        view->setSelection({id});
        spdlog::info("demo copper: {} steps, {} wrong", steps, wrong);
    }
}

} // namespace bl::ui
