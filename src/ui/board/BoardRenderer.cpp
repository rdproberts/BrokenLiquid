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

// A list on the card.
struct Buffer {
    QOpenGLBuffer data;
    size_t capacity = 0;
    board::Seen seen;

    template <class T, class Changes> size_t upload(const std::vector<T>& items, Changes&& changes) {
        const bool grow = items.size() > capacity;
        if (!data.isCreated() && !data.create()) throw std::runtime_error("Cannot create a board buffer.");
        data.bind();
        if (grow) {
            capacity = std::max(items.size(), 2 * capacity);
            data.setUsagePattern(QOpenGLBuffer::DynamicDraw);
            data.allocate(static_cast<int>(capacity * sizeof(T)));
            seen = {};
        }
        size_t bytes = 0;
        for (const auto [first, count] : changes(seen)) {
            data.write(static_cast<int>(first * sizeof(T)), items.data() + first, static_cast<int>(count * sizeof(T)));
            bytes += count * sizeof(T);
        }
        return bytes;
    }
};

struct Buffers {
    Buffer items, marks;
};

QVector4D values(const QColor& c) { return {c.redF(), c.greenF(), c.blueF(), c.alphaF()}; }

} // namespace

struct BoardRenderer::State {
    QOpenGLShaderProgram geometry, paint, grid;
    QOpenGLVertexArrayObject vao;
    std::unique_ptr<QOpenGLFramebufferObject> mask;
    std::map<int, Buffers> buffers;
    std::uint64_t scene = 0; // whose copies they are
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
        return QCoreApplication::translate("BoardRenderer", "The board view needs desktop OpenGL 3.3 or newer."
                                                           " Check the graphics driver.");
    }
    auto& s = *m_state;
    if (!program(s.geometry, shaders::vertex, shaders::fragment)) return s.geometry.log();
    if (!program(s.paint, shaders::screen, shaders::paint)) return s.paint.log();
    if (!program(s.grid, shaders::screen, shaders::grid)) return s.grid.log();
    return {};
}

board::Filled BoardRenderer::text(planar::Point baseline, const QString& label, QFont font, planar::Length height) {
    font.setPixelSize(1024);
    QPainterPath path;
    path.addText(QPointF(), font, label);
    const double scale = static_cast<double>(height) / QFontMetricsF(font).capHeight();
    board::Filled out;
    for (const auto& polygon : path.toSubpathPolygons()) {
        auto& ring = out.rings.emplace_back();
        for (const auto& p : polygon) {
            ring.push_back(baseline + planar::Point{std::llround(p.x() * scale), -std::llround(p.y() * scale)});
        }
    }
    return out;
}

size_t BoardRenderer::draw(const board::Scene& scene, const board::Look& look, const board::Camera& camera, QSize pixels, double grid) {
    if (pixels.isEmpty()) return 0;
    auto& s = *m_state;
    if (s.scene != scene.serial()) {
        s.buffers.clear();
        s.scene = scene.serial();
    }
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
    gl->glClearColor(look.background.redF(), look.background.greenF(), look.background.blueF(), 1);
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
    s.geometry.setUniformValue("side", camera.mirrored ? -1.0f : 1.0f);
    s.paint.bind();
    s.paint.setUniformValue("layerMask", 0);
    s.paint.setUniformValue("lit", values(look.lit));
    s.paint.setUniformValue("pointed", values(look.pointed));
    s.paint.setUniformValue("selected", values(look.selected));
    size_t bytes = 0;
    for (const auto& paint : scene.backToFront(look)) {
        const auto it = scene.lists().find(paint.layer);
        if (it == scene.lists().end() || it->second.items().empty()) continue;
        const auto& list = it->second;
        auto& buffers = s.buffers[paint.layer];
        s.mask->bind();
        gl->glClearColor(0, 0, 0, 0);
        gl->glClear(GL_COLOR_BUFFER_BIT);
        gl->glBlendEquation(GL_MAX);
        s.geometry.bind();
        bytes += buffers.items.upload(list.items(), [&](auto& seen) { return list.changedItems(seen); });
        constexpr int stride = sizeof(board::Instance);
        static_assert(stride == 12 * sizeof(float));
        for (int i = 0; i < 3; ++i) {
            s.geometry.enableAttributeArray(i);
            s.geometry.setAttributeBuffer(i, GL_FLOAT, i * 4 * sizeof(float), 4, stride);
            gl->glVertexAttribDivisor(i, 1);
        }
        bytes += buffers.marks.upload(list.marks(), [&](auto& seen) { return list.changedMarks(seen); });
        s.geometry.enableAttributeArray(3);
        s.geometry.setAttributeBuffer(3, GL_FLOAT, 0, 1, sizeof(float));
        gl->glVertexAttribDivisor(3, 1);
        gl->glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(list.items().size()));
        buffers.marks.data.release();

        gl->glBindFramebuffer(GL_FRAMEBUFFER, target);
        gl->glBlendEquation(GL_FUNC_ADD);
        gl->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        gl->glBindTexture(GL_TEXTURE_2D, s.mask->texture());
        s.paint.bind();
        const auto& c = paint.colour;
        s.paint.setUniformValue("colour", c.redF(), c.greenF(), c.blueF(), static_cast<float>(paint.opacity));
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        gl->glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (grid > 0.0) {
        const auto part = [grid](double at) { return static_cast<float>(at / grid - std::round(at / grid)); };
        gl->glBlendEquation(GL_FUNC_ADD);
        gl->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        s.grid.bind();
        s.grid.setUniformValue("colour", values(look.grid));
        s.grid.setUniformValue("centre", 0.5f * float(pixels.width()), 0.5f * float(pixels.height()));
        s.grid.setUniformValue("start", part(x - planar::toMm(look.gridAt.x)), part(y - planar::toMm(look.gridAt.y)));
        s.grid.setUniformValue("pitch", static_cast<float>(grid * camera.pixelsPerMm));
        s.grid.setUniformValue("side", camera.mirrored ? -1.0f : 1.0f);
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    s.paint.release();
    s.vao.release();
    gl->glDisable(GL_BLEND);
    return bytes;
}

} // namespace bl::ui
