#pragma once

// The mouse and the keys on a layout, for demos that use its tools as somebody would.

#include "ui/board/LayoutView.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>

namespace bl::ui::hand {

inline void mouse(LayoutView* view, planar::Point at, QEvent::Type type) {
    const QPointF pixel = view->toPixel({planar::toMm(at.x), planar::toMm(at.y)});
    QMouseEvent e(type, pixel, view->mapToGlobal(pixel), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                  type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view, &e);
}
inline void click(LayoutView* view, planar::Point at) {
    for (const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) mouse(view, at, type);
}
inline void drag(LayoutView* view, planar::Point from, planar::Point to) {
    mouse(view, from, QEvent::MouseMove);
    mouse(view, from, QEvent::MouseButtonPress);
    mouse(view, {(from.x + to.x) / 2, (from.y + to.y) / 2}, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseButtonRelease);
}
inline void press(LayoutView* view, int key) {
    QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier), up(QEvent::KeyRelease, key, Qt::NoModifier);
    QApplication::sendEvent(view, &down);
    QApplication::sendEvent(view, &up);
}

} // namespace bl::ui::hand
