#pragma once

#include "board/Scene.h"

#include <QFont>
#include <QSize>
#include <QString>
#include <QSurfaceFormat>

#include <memory>

namespace bl::ui {

// One renderer per current Qt context. Its copies of the lists follow what changes; when the context changes, a new one
// starts from the same lists.
// Destroy the renderer while the context is current, before destroying the surface.
class BoardRenderer {
public:
    static QSurfaceFormat format();
    static bool supported(const QSurfaceFormat& format);
    // The outlines of a text, whose capitals are that high. It needs no texture and stays sharp at any zoom.
    static board::Filled text(planar::Point baseline, const QString& label, QFont font, planar::Length height);

    BoardRenderer();
    ~BoardRenderer();
    QString initialise();
    // Draw into the current framebuffer, back to front, with a point every `grid` mm over all if it is not 0. Return bytes
    // uploaded.
    size_t draw(const board::Scene& scene, const board::Look& look, const board::Camera& camera, QSize pixels, double grid = 0.0);

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace bl::ui
