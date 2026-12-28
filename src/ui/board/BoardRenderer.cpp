#include "ui/board/BoardRenderer.h"
#include "ui/board/BoardShaders.h"

#include <QCoreApplication>
#include <QFontMetricsF>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QPainterPath>
#include <QVector4D>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::ui {
namespace {

bool program(QOpenGLShaderProgram& out, const char* vertex, const char* fragment) {
    return out.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) &&
           out.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) && out.link();
}

struct Buffer {
    QOpenGLBuffer data;
    size_t capacity = 0;

    size_t upload(board::DisplayList& list) {
        const auto& items = list.items();
        const bool grow = items.size() > capacity;
        if (!data.isCreated() && !data.create()) throw std::runtime_error("Cannot create a board buffer.");
        data.bind();
        constexpr size_t stride = sizeof(board::Instance);
        static_assert(stride == 12 * sizeof(float));
        if (grow) {
            capacity = std::max(items.size(), 2 * capacity);
            data.setUsagePattern(QOpenGLBuffer::DynamicDraw);
            data.allocate(static_cast<int>(capacity * stride));
        }
        size_t bytes = 0;
        for (const auto [first, count] : list.takeChanges(grow)) {
            data.write(static_cast<int>(first * stride), items.data() + first, static_cast<int>(count * stride));
            bytes += count * stride;
        }
        return bytes;
    }
};

} // namespace

struct BoardRenderer::State {
    QOpenGLShaderProgram geometry, paint;
    QOpenGLVertexArrayObject vao;
    std::unique_ptr<QOpenGLFramebufferObject> mask;
    std::map<board::Layer, Buffer> buffers;
};

BoardRenderer::BoardRenderer() : m_state(std::make_unique<State>()) {}
BoardRenderer::~BoardRenderer() = default;

QSurfaceFormat BoardRenderer::format() {
    QSurfaceFormat f;
    f.setRenderableType(QSurfaceFormat::OpenGL);
    f.setVersion(3, 3);
    f.setProfile(QSurfaceFormat::CoreProfile);
    return f;
}

bool BoardRenderer::supported(const QSurfaceFormat& f) {
    return f.renderableType() != QSurfaceFormat::OpenGLES && f.version() >= std::pair{3, 3};
}

QString BoardRenderer::initialise() {
    const auto* context = QOpenGLContext::currentContext();
    if (!context || !supported(context->format()) || !m_state->vao.create()) {
        return QCoreApplication::translate("BoardRenderer", "Board Preview needs desktop OpenGL 3.3 or newer."
                                                           " Check the graphics driver.");
    }
    auto& s = *m_state;
    if (!program(s.geometry, shaders::vertex, shaders::fragment)) return s.geometry.log();
    if (!program(s.paint, shaders::screen, shaders::paint)) return s.paint.log();
    return {};
}

void BoardRenderer::text(board::DisplayList& list, planar::Point baseline, const QString& label,
                         QFont font, std::int64_t height) {
    // Build outlines once at high resolution so glyphs need no texture when zoomed.
    font.setPixelSize(1024);
    QPainterPath path;
    path.addText(QPointF(), font, label);
    const double scale = height / QFontMetricsF(font).capHeight();
    std::vector<std::vector<planar::Point>> rings;
    for (const auto& polygon : path.toSubpathPolygons()) {
        auto& ring = rings.emplace_back();
        for (const auto& p : polygon) {
            ring.push_back(baseline + planar::Point{std::llround(p.x() * scale), -std::llround(p.y() * scale)});
        }
    }
    list.fill(rings);
}

size_t BoardRenderer::draw(board::DisplayLayers& lists, std::span<const LayerPaint> order,
                           BoardCamera camera, QSize pixels, QColor background) {
    if (pixels.isEmpty()) return 0;
    auto& s = *m_state;
    auto* gl = QOpenGLContext::currentContext()->extraFunctions();
    GLint target = 0;
    gl->glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    if (!s.mask || s.mask->size() != pixels) {
        s.mask = std::make_unique<QOpenGLFramebufferObject>(pixels);
        if (!s.mask->isValid()) throw std::runtime_error("Cannot create the board layer mask.");
    }
    gl->glBindFramebuffer(GL_FRAMEBUFFER, target);
    gl->glViewport(0, 0, pixels.width(), pixels.height());
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_SCISSOR_TEST);
    gl->glClearColor(background.redF(), background.greenF(), background.blueF(), 1);
    gl->glClear(GL_COLOR_BUFFER_BIT);
    gl->glEnable(GL_BLEND);
    gl->glActiveTexture(GL_TEXTURE0);
    s.vao.bind();
    s.geometry.bind();
    const double x = camera.centre.x(), y = camera.centre.y();
    s.geometry.setUniformValue("camera", QVector4D(std::trunc(x), std::trunc(y), x - std::trunc(x),
                                                   y - std::trunc(y)));
    s.geometry.setUniformValue("viewport", float(pixels.width()), float(pixels.height()));
    s.geometry.setUniformValue("zoom", static_cast<float>(camera.pixelsPerMm));
    size_t bytes = 0;
    for (const auto& paint : order) {
        auto it = lists.find(paint.layer);
        if (it == lists.end() || paint.opacity <= 0 || it->second.items().empty()) continue;
        auto& list = it->second;
        auto& buffer = s.buffers[paint.layer];
        s.mask->bind();
        gl->glClearColor(0, 0, 0, 0);
        gl->glClear(GL_COLOR_BUFFER_BIT);
        gl->glBlendEquation(GL_MAX);
        s.geometry.bind();
        bytes += buffer.upload(list);
        for (int i = 0; i < 3; ++i) {
            s.geometry.enableAttributeArray(i);
            s.geometry.setAttributeBuffer(i, GL_FLOAT, i * 4 * sizeof(float), 4, sizeof(board::Instance));
            gl->glVertexAttribDivisor(i, 1);
        }
        gl->glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(list.items().size()));
        buffer.data.release();

        gl->glBindFramebuffer(GL_FRAMEBUFFER, target);
        gl->glBlendEquation(GL_FUNC_ADD);
        gl->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        gl->glBindTexture(GL_TEXTURE_2D, s.mask->texture());
        s.paint.bind();
        s.paint.setUniformValue("layerMask", 0);
        const auto& c = paint.colour;
        s.paint.setUniformValue("colour", c.redF(), c.greenF(), c.blueF(), c.alphaF() * paint.opacity);
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        gl->glBindTexture(GL_TEXTURE_2D, 0);
    }
    s.geometry.release();
    s.vao.release();
    gl->glDisable(GL_BLEND);
    return bytes;
}

} // namespace bl::ui
