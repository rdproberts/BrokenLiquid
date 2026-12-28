#pragma once

#include "board/Scene.h"

#include <QOpenGLWidget>

#include <functional>
#include <memory>

class QPainter;

namespace bl::ui {

class BoardRenderer;

// The part of a canvas that the graphics card draws: a board, and over it what the canvas paints. The mouse goes through it
// to the canvas.
class BoardSurface final : public QOpenGLWidget {
    Q_OBJECT
public:
    struct Frame {
        const board::Scene* scene = nullptr;
        const board::Look* look = nullptr;
        board::Camera camera; // in device pixels
        double grid = 0.0;    // mm from point to point; 0: none
    };

    static bool possible(); // on this computer; found out once
    BoardSurface(std::function<Frame()> frame, std::function<void(QPainter&)> over, QWidget* parent);
    ~BoardSurface() override;

signals:
    void failed(); // it draws nothing any more: paint the board without it

protected:
    void initializeGL() override;
    void paintGL() override;

private:
    void release();
    void fail(const QString& why);

    std::function<Frame()> m_frame;
    std::function<void(QPainter&)> m_over;
    std::unique_ptr<BoardRenderer> m_renderer;
    QMetaObject::Connection m_cleanup;
};

} // namespace bl::ui
