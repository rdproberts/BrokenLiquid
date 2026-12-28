#include "ui/board/BoardPreview.h"
#include "ui/board/BoardRenderer.h"

#include <QCoreApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QOpenGLWidget>
#include <QWheelEvent>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::ui {
namespace {

using board::Instance;
using board::Layer;
using board::LayerKind;
using planar::Point;
using planar::fromMm;

constexpr Layer substrate{LayerKind::Outline}, bottom{LayerKind::Copper, true}, top{},
    ink{LayerKind::Silkscreen};
constexpr double pi = std::numbers::pi;

Point at(double x, double y) { return {fromMm(x), fromMm(y)}; }

void sample(board::DisplayLayers& layers, QFont font) {
    using Loop = std::vector<Point>;
    std::vector<Loop> outline{{at(-50, -24), at(-47, -27), at(47, -27), at(50, -24),
                               at(50, 24), at(47, 27), at(-47, 27), at(-50, 24)}};
    auto& silk = layers[ink];
    auto& front = layers[top];
    auto& back = layers[bottom];
    for (int x : {-45, 45}) {
        for (int y : {-22, 22}) {
            auto& hole = outline.emplace_back();
            for (int i = 0; i < 96; ++i) {
                const double a = 2 * pi * i / 96;
                hole.push_back(at(x + 1.7 * std::cos(a), y + 1.7 * std::sin(a)));
            }
            silk.add(Instance::arc(at(x, y), at(x + 2.5, y), 2 * pi, fromMm(0.18)));
        }
    }
    layers[substrate].fill(outline);
    const auto line = [](auto& list, Point a, Point b, double width) {
        list.add(Instance::line(a, b, fromMm(width)));
    };
    for (int side : {-1, 1}) {
        for (int i = 0; i < 8; ++i) {
            const double y = (3.5 - i) * 3.6;
            const auto pin = at(side * 9, y * 0.64);
            const auto pad = at(side * 40, y);
            auto& copper = (i + side + 1) % 3 == 0 ? back : front;
            const auto a = at(side * (14 + i * 1.5), y * 0.64);
            const auto b = at(side * (14 + i * 1.5 + std::abs(y * 0.36)), y);
            const double width = i == 4 ? 0.02 : 0.48;
            line(copper, pin, a, width);
            line(copper, a, b, width);
            line(copper, b, pad, width);
            front.add(Instance::box(pin, at(4, 1.2), fromMm(0.25)));
            if (i == 0) front.add(Instance::box(pad, at(2.5, 2.5), fromMm(0.45)));
            else front.add(Instance::disc(pad, fromMm(2.5)));
            silk.add(Instance::arc(pad, at(side * 40 + 1.55, y), 2 * pi, fromMm(0.08)));
        }
        line(silk, at(6 * side, -10), at(6 * side, 10), 0.18);
        line(silk, at(-6, 10 * side), at(6, 10 * side), 0.18);
        line(silk, at(37 * side, -15), at(37 * side, 15), 0.16);
    }
    silk.add(Instance::disc(at(-4.3, 8.3), fromMm(1.1)));
    for (int i = 0; i < 3; ++i) {
        const double r = 4 + i * 1.2;
        line(back, at(-31 - r, -4), at(-31 - r, 10), 0.46);
        back.add(Instance::arc(at(-31, 10), at(-31 - r, 10), -pi / 2, fromMm(0.46)));
        line(back, at(-31, 10 + r), at(29, 10 + r), 0.46);
        back.add(Instance::arc(at(29, 10), at(29 + r, 10), pi / 2, fromMm(0.46)));
        line(back, at(29 + r, 10), at(29 + r, -4), 0.46);
    }
    const auto label = [&](double x, double y, const QString& name, double height = 1.8) {
        BoardRenderer::text(silk, at(x, y), name, font, fromMm(height));
    };
    label(-38, 20, QCoreApplication::translate("BoardPreview", "Board Preview"), 3.0);
    label(-2, -1, QStringLiteral("U1"));
    label(-42, 16, QStringLiteral("J1"));
    label(38, 16, QStringLiteral("J2"));
    label(24, -23, QStringLiteral("BL   /   01"));
    line(silk, at(-38, -18), at(38, -18), 0.02);
    for (int i = 0; i < 7; ++i) {
        line(front, at(-37, -22 + i * 0.55), at(15, -22 + i * 0.55), 0.005 * (1 << i));
    }
}

class Preview final : public QOpenGLWidget {
public:
    explicit Preview(QWidget* parent) : QOpenGLWidget(parent) {
        setFormat(BoardRenderer::format());
        setCursor(Qt::OpenHandCursor);
        sample(m_lists, font());
    }

    ~Preview() override {
        QObject::disconnect(m_cleanup);
        release();
    }

protected:
    void initializeGL() override {
        m_cleanup = connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, [this] { release(); },
                            Qt::DirectConnection);
        m_renderer = std::make_unique<BoardRenderer>();
        if (const auto problem = m_renderer->initialise(); !problem.isEmpty()) {
            failed(problem);
        }
    }

    void paintGL() override {
        if (!m_renderer) return;
        const double ratio = devicePixelRatioF();
        if (m_scale == 0) m_scale = std::min(width() / 112.0, height() / 63.0);
        try {
            const auto sent = m_renderer->draw(m_lists, m_order, {m_centre, m_scale * ratio},
                                               size() * ratio, QColor(18, 24, 33));
            if (sent) spdlog::info("board-renderer: {} layers, {} bytes uploaded", m_order.size(), sent);
        } catch (const std::exception& e) {
            failed(QString::fromUtf8(e.what()));
        }
    }

    void mousePressEvent(QMouseEvent* e) override {
        m_last = e->position();
        setCursor(Qt::ClosedHandCursor);
    }
    void mouseReleaseEvent(QMouseEvent*) override { setCursor(Qt::OpenHandCursor); }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!m_scale || !(e->buttons() & (Qt::LeftButton | Qt::MiddleButton))) return;
        const auto delta = (e->position() - m_last) / m_scale;
        m_centre += QPointF(-delta.x(), delta.y());
        m_last = e->position();
        update();
    }
    void wheelEvent(QWheelEvent* e) override {
        if (!m_scale) return;
        const double old = m_scale;
        m_scale = std::clamp(old * std::exp2(e->angleDelta().y() / 480.0), 0.1, 100000.0);
        const QPointF p = e->position() - QPointF(width() / 2.0, height() / 2.0);
        m_centre += QPointF(p.x(), -p.y()) * (1 / old - 1 / m_scale);
        update();
    }

private:
    void failed(const QString& error) {
        spdlog::error("board-renderer: {}", error.toStdString());
        m_renderer.reset();
        auto* label = new QLabel(tr("Board Preview could not draw. Check the graphics driver."), this);
        label->setGeometry(rect());
        label->setAlignment(Qt::AlignCenter);
        label->show();
    }
    void release() {
        if (!m_renderer) return;
        makeCurrent();
        m_renderer.reset();
        doneCurrent();
    }

    board::DisplayLayers m_lists;
    std::vector<LayerPaint> m_order{{substrate, QColor(24, 66, 67)}, {bottom, QColor(64, 197, 255), 0.86f},
                                    {top, QColor(255, 167, 83), 0.95f}, {ink, QColor(219, 247, 244)}};
    std::unique_ptr<BoardRenderer> m_renderer;
    QMetaObject::Connection m_cleanup;
    double m_scale = 0;
    QPointF m_centre, m_last;
};

} // namespace

QWidget* boardPreview(QWidget* parent) {
    QOpenGLContext probe;
    probe.setFormat(BoardRenderer::format());
    if (!probe.create() || !BoardRenderer::supported(probe.format())) {
        auto* message = new QLabel(QCoreApplication::translate(
            "BoardPreview", "Board Preview needs desktop OpenGL 3.3 or newer. Check the graphics driver."), parent);
        message->setAlignment(Qt::AlignCenter);
        return message;
    }
    return new Preview(parent);
}

} // namespace bl::ui
