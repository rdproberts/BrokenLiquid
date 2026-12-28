#pragma once

#include "board/DisplayList.h"

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QSurfaceFormat>

#include <memory>

namespace bl::ui {

struct LayerPaint {
    board::Layer layer;
    QColor colour;
    float opacity = 1;
};

struct BoardCamera {
    QPointF centre; // mm
    double pixelsPerMm = 1; // device pixels
};

// One renderer per current Qt context. Keep the lists when the context changes.
// Destroy the renderer while the context is current, before destroying the surface.
class BoardRenderer {
public:
    static QSurfaceFormat format();
    static bool supported(const QSurfaceFormat& format);
    static void text(board::DisplayList& list, planar::Point baseline, const QString& label,
                     QFont font, std::int64_t height);

    BoardRenderer();
    ~BoardRenderer();
    QString initialise();
    // Draw into the current framebuffer, back to front. Return bytes uploaded.
    size_t draw(board::DisplayLayers& lists, std::span<const LayerPaint> order, BoardCamera camera,
                QSize pixels, QColor background);

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace bl::ui
