#pragma once

#include <QWheelEvent>

namespace bl::ui {

// The wheel scrolls the panel over it, and does not change the box by accident.
template <class Box> struct Quiet : Box {
    using Box::Box;
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

} // namespace bl::ui
