// The layout of a board of 200 parts: --smoke-demo layout-view. -net: a track is selected, and its net lit up. -near: close
// enough for the names. -below: from below, with the bottom copper worked on. -part: a part is selected. -measure: between two
// pads. -many: 50,000 tracks, and how long showing and changing them takes.

#include "bench/LayoutFixture.h"
#include "board/BoardDocument.h"
#include "core/Settings.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutTools.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

void click(LayoutView* view, drawing::P2 at) {
    const QPointF pixel = view->toPixel(at);
    for (const auto& [type, button, down] : {std::tuple(QEvent::MouseMove, Qt::NoButton, Qt::NoButton), {QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton},
                                             {QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton}}) {
        QMouseEvent e(type, pixel, view->mapToGlobal(pixel), button, down, Qt::NoModifier);
        QApplication::sendEvent(view, &e);
    }
}

} // namespace

void MainWindow::runLayoutDemo(const QString& demo) {
    if (demo.startsWith(QLatin1String("layout-files"))) {
        runFilesDemo(demo);
        return;
    }
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    const bool many = demo.endsWith(QLatin1String("-many"));
    board::BoardDocument* d = newBoard();
    board::Design design = bench::boardOf(many ? 2'000 : 200);
    bench::route(design, many ? 50'000 : 900);
    bench::dress(design);
    d->transact(tr("Example"), [&](board::Design& now) {
        now = design;
        return true;
    });
    LayoutView* view = m_activeView->board()->layout();
    view->changeLook([](board::Look& look) { // and not as the last demo left it
        board::show(board::LayoutPreset::All, look);
        look.fromBelow = false;
    });
    QApplication::processEvents();
    QElapsedTimer clock;
    clock.start();
    m_activeView->board()->showLayout(true);
    QApplication::processEvents();
    spdlog::info("demo layout: {} parts, {} tracks shown in {:.0f} ms", design.layout.placements.size(), design.layout.tracks.size(),
                 static_cast<double>(clock.nsecsElapsed()) / 1e6);
    if (many) {
        clock.restart();
        const board::Track track = *design.layout.tracks.begin();
        d->transact(tr("Example"), [&](board::Design& now) { return now.layout.tracks.edit(track.id, [](board::Track& t) { t.width *= 2; }); });
        QApplication::processEvents();
        spdlog::info("demo layout: one track changed in {:.1f} ms", static_cast<double>(clock.nsecsElapsed()) / 1e6);
        return;
    }
    const auto zoom = [&](drawing::P2 to, double times) {
        view->zoomBy(times);
        const QPointF off = view->toPixel(to) - QRectF(view->rect()).center();
        view->navigate({.x = -off.x() / view->height(), .y = off.y() / view->height()}, false);
    };
    const auto mm = [](planar::Point p) { return drawing::P2{planar::toMm(p.x), planar::toMm(p.y)}; };
    const board::Placement* part = design.layout.placements.sorted().at(2);
    if (demo.endsWith(QLatin1String("-net"))) {
        const board::Track* longest = design.layout.tracks.sorted().front();
        for (const board::Track& t : design.layout.tracks) {
            const planar::Point a = t.to - t.from, b = longest->to - longest->from;
            longest = std::hypot(a.x, a.y) > std::hypot(b.x, b.y) ? &t : longest;
        }
        const planar::Point middle{(longest->from.x + longest->to.x) / 2, (longest->from.y + longest->to.y) / 2};
        click(view, mm(middle));
    } else if (demo.endsWith(QLatin1String("-near"))) {
        zoom(mm(part->place.at), 14.0);
    } else if (demo.endsWith(QLatin1String("-below"))) {
        view->changeLook([](board::Look& look) {
            board::show(board::LayoutPreset::Bottom, look);
            look.active = board::sceneLayer(board::Layer{board::LayerKind::Copper, true});
        });
    } else if (demo.endsWith(QLatin1String("-part"))) {
        zoom(mm(part->place.at), 5.0);
        const planar::Point pad = board::Parts(design).pads(*part).back().pad.at;
        click(view, mm(pad + planar::Point{300'000, 0})); // beside the track that ends there
    } else if (demo.endsWith(QLatin1String("-measure"))) {
        zoom(mm(part->place.at), 5.0);
        startLayoutTool(true);
        const board::Placement* other = design.layout.placements.sorted().at(3);
        const board::Parts parts(design);
        click(view, mm(parts.pads(*part).front().pad.at));
        click(view, mm(parts.pads(*other).front().pad.at));
    }
}

} // namespace bl::ui
