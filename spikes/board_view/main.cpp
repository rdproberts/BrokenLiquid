#include "Model.h"
#include "ui/board/BoardRenderer.h"
#include "ui/board/BoardPreview.h"

#include <QApplication>
#include <QWidget>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>

int main(int argc, char** argv) {
    using namespace bl;
    using namespace bl::view_trial;
    using Clock = std::chrono::steady_clock;
    QApplication app(argc, argv);
    if (app.arguments().contains(QStringLiteral("--preview"))) {
        std::unique_ptr<QWidget> window(ui::boardPreview(nullptr));
        window->setWindowTitle(QCoreApplication::translate("BoardPreview", "Board Preview"));
        window->resize(1080, 640);
        window->show();
        return app.exec();
    }
    QOpenGLContext context;
    context.setFormat(ui::BoardRenderer::format());
    if (!context.create()) {
        std::cerr << "Cannot create the desktop OpenGL context.\n";
        return 2;
    }
    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    if (!context.makeCurrent(&surface)) {
        std::cerr << "Cannot make the trial surface current.\n";
        return 2;
    }
    auto* gl = context.functions();
    std::cout << gl->glGetString(GL_RENDERER) << ", " << gl->glGetString(GL_VERSION) << std::endl;
    ui::BoardRenderer renderer;
    if (const auto problem = renderer.initialise(); !problem.isEmpty()) {
        std::cerr << problem.toStdString() << '\n';
        return 2;
    }
    const QSize size(1920, 1080);
    QOpenGLFramebufferObject target(size);
    if (!target.bind()) return 2;
    auto layers = model();
    std::array order{ui::LayerPaint{bottom, QColor(60, 190, 230), 0.8f},
                     ui::LayerPaint{top, QColor(255, 155, 90)}};
    const auto draw = [&](ui::BoardCamera camera) {
        const auto bytes = renderer.draw(layers, order, camera, size, Qt::black);
        gl->glFinish();
        return bytes;
    };
    if (draw({{}, 4}) != count * sizeof(board::Instance)) return 3;
    std::array<double, 180> frames;
    for (size_t i = 0; i < frames.size(); ++i) {
        const double t = i * 2 * std::numbers::pi / frames.size();
        const ui::BoardCamera camera{{40 * std::sin(t), 25 * std::cos(t)}, 8 - 4 * std::cos(t)};
        const auto start = Clock::now();
        const auto sent = draw(camera);
        const auto stop = Clock::now();
        if (sent || gl->glGetError() != GL_NO_ERROR) return 4;
        frames[i] = std::chrono::duration<double, std::milli>(stop - start).count();
    }
    std::sort(frames.begin(), frames.end());
    const auto half = frames.size() / 2;
    std::cout << count << " items, " << frames.size() << " frames, median "
              << (frames[half - 1] + frames[half]) / 2 << " ms, worst " << frames.back()
              << " ms, geometry uploaded while navigating 0 bytes" << std::endl;

    // Verify visible output, a colour-only edit and a single track update outside timing.
    order[1].colour = Qt::red;
    if (draw({{}, 10})) return 5;
    const auto pad = target.toImage().pixelColor(960, 540);
    if (pad.red() < 240 || pad.blue() > 5 || !target.bind()) return 6;
    layers.at(top).replace(0, board::Instance::line({}, {1'000'000, 0}, 100'000));
    if (draw({{}, 10}) != sizeof(board::Instance)) return 7;
    std::cout << "Colour and single-track updates verified.\n";
}
