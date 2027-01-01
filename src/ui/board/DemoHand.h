#pragma once

// The mouse and the keys on a sheet or a layout, for demos that use its tools as somebody would.

#include "ui/board/LayoutView.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>

namespace bl::ui::hand {

inline void mouse(SheetCanvas* view, drawing::P2 at, QEvent::Type type) {
    const QPointF pixel = view->toPixel(at);
    QMouseEvent e(type, pixel, view->mapToGlobal(pixel), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                  type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view, &e);
}
inline void click(SheetCanvas* view, drawing::P2 at) {
    for (const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) mouse(view, at, type);
}
inline void drag(SheetCanvas* view, drawing::P2 from, drawing::P2 to) {
    mouse(view, from, QEvent::MouseMove);
    mouse(view, from, QEvent::MouseButtonPress);
    mouse(view, (from + to) * 0.5, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseButtonRelease);
}
inline void press(SheetCanvas* view, int key) {
    QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier), up(QEvent::KeyRelease, key, Qt::NoModifier);
    QApplication::sendEvent(view, &down);
    QApplication::sendEvent(view, &up);
}

// The same with the whole nanometres of a board.
inline drawing::P2 millimetres(planar::Point at) { return {planar::toMm(at.x), planar::toMm(at.y)}; }
inline void mouse(LayoutView* view, planar::Point at, QEvent::Type type) { mouse(static_cast<SheetCanvas*>(view), millimetres(at), type); }
inline void click(LayoutView* view, planar::Point at) { click(static_cast<SheetCanvas*>(view), millimetres(at)); }
inline void drag(LayoutView* view, planar::Point from, planar::Point to) { drag(static_cast<SheetCanvas*>(view), millimetres(from), millimetres(to)); }

} // namespace bl::ui::hand
