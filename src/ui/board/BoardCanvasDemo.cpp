#include "board/ScenePicture.h"
#include "doc/Document.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPreview.h"
#include "ui/board/BoardSurface.h"

#include <BRepPrimAPI_MakeBox.hxx>

#include <QApplication>
#include <QDockWidget>
#include <QMouseEvent>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QWheelEvent>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

void mouse(QWidget* canvas, QEvent::Type type, QPointF at) {
    const bool move = type == QEvent::MouseMove, up = type == QEvent::MouseButtonRelease;
    QMouseEvent e(type, at, canvas->mapToGlobal(at), move ? Qt::NoButton : Qt::LeftButton, up ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &e);
}

// How far the picture of the graphics card is from the one painted without it: the part of the pixels that differ clearly.
double difference(BoardPreview& canvas) {
    const auto* surface = canvas.findChild<BoardSurface*>();
    if (!surface) {
        return -1.0;
    }
    const QImage card = const_cast<BoardSurface*>(surface)->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
    const double ratio = canvas.devicePixelRatioF();
    const drawing::P2 middle = canvas.toSheet(QRectF(surface->geometry()).center());
    const double scale = canvas.toPixel({1, 0}).x() - canvas.toPixel({0, 0}).x();
    const QImage painted = board::pictureOf(canvas.scene(), canvas.look(), {{middle.x, middle.y}, std::abs(scale) * ratio, canvas.look().fromBelow}, card.size())
                               .convertToFormat(QImage::Format_RGB32);
    qint64 off = 0;
    for (int y = 0; y < card.height(); ++y) {
        for (int x = 0; x < card.width(); ++x) {
            const QRgb a = card.pixel(x, y), b = painted.pixel(x, y);
            off += std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))}) > 48;
        }
    }
    return static_cast<double>(off) / (static_cast<double>(card.width()) * card.height());
}

} // namespace

// board-canvas: zooms in, lights up a net and selects by click. -below: seen from the other side, its copper in front.
// -slow: without the graphics card. -beside: next to a 3D view; -beside-alone, -beside-left: then one of the two is closed.
void MainWindow::runBoardCanvasDemo(const QString& demo) {
    const bool beside = demo.startsWith(QLatin1String("board-canvas-beside"));
    auto* canvas = new BoardPreview(nullptr);
    connect(canvas, &SheetCanvas::paintsSlowly, this, [this](const QString& why) { statusBar()->showMessage(why); });
    if (beside) {
        newPart()->transact(tr("Import"), [&](doc::PartModel& m) {
            doc::addImport(m, BRepPrimAPI_MakeBox(60, 20, 40).Shape(), tr("Box"), {}, {});
            return true;
        });
        auto* dock = new QDockWidget(tr("Layout"), this);
        dock->setWidget(canvas);
        addDockWidget(Qt::RightDockWidgetArea, dock);
        resizeDocks({dock}, {width() / 2}, Qt::Horizontal);
        resizeDocks({dock}, {height() / 2}, Qt::Vertical);
        if (demo.endsWith(QLatin1String("-alone"))) { // the board goes, and the 3D view draws on
            QTimer::singleShot(800, this, [this, dock] {
                delete dock;
                m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
            });
        } else if (demo.endsWith(QLatin1String("-left"))) {
            QTimer::singleShot(800, this, [this, canvas] {
                removeDocument(m_activeView); // without asking about the box
                canvas->zoomBy(1.5);
            });
        }
        return;
    }
    if (demo.endsWith(QLatin1String("-slow"))) {
        canvas->useCard(false);
    }
    m_central->setCurrentIndex(m_central->addWidget(canvas));
    QTimer::singleShot(200, canvas, [canvas, demo] {
        if (demo.endsWith(QLatin1String("-below"))) {
            canvas->look().fromBelow = true;
            canvas->look().active = 1;
            canvas->look().others = 0.35;
            canvas->boardChanged();
        }
        canvas->setGrid(0);
        const double apart = difference(*canvas);
        canvas->setGrid(1);
        canvas->addItems();
        const drawing::P2 place{-9, 1.152}; // the pad of net 3 on the chip
        const auto before = canvas->toPixel(place);
        QWheelEvent wheel(before, canvas->mapToGlobal(before), {}, {0, 240}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        const bool stayed = (canvas->toPixel(place) - before).manhattanLength() < 0.01;
        canvas->scene().mark(board::Lit, {canvas->net(3)});
        canvas->boardChanged();
        mouse(canvas, QEvent::MouseButtonPress, canvas->toPixel({-20, -10}));
        mouse(canvas, QEvent::MouseMove, canvas->toPixel({4, -20}));
        mouse(canvas, QEvent::MouseButtonRelease, canvas->toPixel({5, -23.5}));
        const auto caught = canvas->selection().size();
        mouse(canvas, QEvent::MouseButtonPress, canvas->toPixel(place));
        mouse(canvas, QEvent::MouseButtonRelease, canvas->toPixel(place));
        mouse(canvas, QEvent::MouseMove, canvas->toPixel({38.7, 9})); // over the second connector
        spdlog::info("demo board-canvas: {:.4f} of the pixels differ from the painted picture, zoom about the pointer {}, {} caught, {} selected, {} lit up",
                     apart, stayed, caught, canvas->selection().size(), canvas->scene().of(canvas->net(3)).size());
    });
}

} // namespace bl::ui
