#include "ui/board/BoardSurface.h"

#include "ui/board/BoardRenderer.h"

#include <QOpenGLContext>
#include <QOpenGLPaintDevice>
#include <QPainter>
#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {

bool BoardSurface::possible() {
    static const bool found = [] {
        QOpenGLContext probe;
        probe.setFormat(BoardRenderer::format());
        return probe.create() && BoardRenderer::supported(probe.format());
    }();
    return found;
}

BoardSurface::BoardSurface(std::function<Frame()> frame, std::function<void(QPainter&)> over, QWidget* parent)
    : QOpenGLWidget(parent), m_frame(std::move(frame)), m_over(std::move(over)) {
    QSurfaceFormat format = BoardRenderer::format();
    format.setSamples(4); // for the smooth lines of what comes over it
    setFormat(format);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
}

BoardSurface::~BoardSurface() {
    disconnect(m_cleanup);
    release();
}

void BoardSurface::release() {
    if (m_renderer) {
        makeCurrent();
        m_renderer.reset();
        doneCurrent();
    }
}

void BoardSurface::fail(const QString& why) {
    spdlog::error("board view: {}", why.toStdString());
    m_renderer.reset();
    QTimer::singleShot(0, this, &BoardSurface::failed); // not while it is being painted: it may be deleted for it
}

void BoardSurface::initializeGL() { // again when it moves to another window
    m_cleanup = connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, [this] { release(); }, Qt::DirectConnection);
    m_renderer = std::make_unique<BoardRenderer>();
    if (const QString problem = m_renderer->initialise(); !problem.isEmpty()) {
        fail(problem);
    }
}

void BoardSurface::paintGL() {
    if (!m_renderer) {
        return;
    }
    const Frame frame = m_frame();
    if (!frame.scene) {
        return;
    }
    try {
        m_renderer->draw(*frame.scene, *frame.look, frame.camera, size() * devicePixelRatioF(), frame.grid);
    } catch (const std::exception& e) {
        fail(QString::fromUtf8(e.what()));
        return;
    }
    // Not on the widget itself: while a picture of the window is taken, that is not what the card draws on.
    QOpenGLPaintDevice device(size() * devicePixelRatioF());
    device.setDevicePixelRatio(devicePixelRatioF());
    QPainter painter(&device);
    m_over(painter);
}

} // namespace bl::ui
