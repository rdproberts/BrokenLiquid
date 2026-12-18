#pragma once

#include "render/OcctViewer.h"

#include <AIS_Shape.hxx>
#include <gp_Ax1.hxx>

#include <QObject>
#include <QPointF>
#include <QPointer>

#include <optional>
#include <vector>

namespace bl::ui {

// Handles to set lengths with the mouse (PLAN.md 7.3): arrows along lines, each where its length puts
// it. Pressing on an arrow and dragging changes its length along its line, in round steps for the
// zoom; the field the length is typed in shows it as it changes. Every other press goes on to what
// the view had before (picking faces, dragging components). While it lives the view's input is its.
// Give it an owner other than the view: it lets go of the view when deleted, and does nothing more if
// the view went first.
class LengthHandle : public QObject, public render::ViewerInput {
    Q_OBJECT
public:
    explicit LengthHandle(render::OcctViewer& viewer, QObject* parent = nullptr);
    ~LengthHandle() override;

    render::OcctViewer* viewer() const { return m_viewer; }

    // Arrow `arrow` (0, 1, ...) measures along `line`: `value` puts its foot at the line's location
    // plus `value` along its direction. It is `size` mm long and points along the line.
    void show(int arrow, const gp_Ax1& line, double value, double size);
    void hide(int arrow);
    void hideAll();
    bool dragging() const { return m_dragging >= 0; }
    // Where an arrow's foot and tip are in the view (logical pixels); nothing while it is hidden.
    std::optional<std::pair<QPointF, QPointF>> onScreen(int arrow) const;

    bool mousePress(QMouseEvent* event) override;
    void mouseMove(QMouseEvent* event) override;
    bool mouseRelease(QMouseEvent* event) override;
    bool mouseDoubleClick(QMouseEvent* event) override;
    bool ownsButtons() const override;
    void viewChanged() override;

signals:
    void dragged(int arrow, double value); // as an arrow is dragged
    void released(int arrow, double value); // where it was let go

private:
    struct Arrow {
        bool shown = false;
        gp_Ax1 line;
        double value = 0.0;
        double size = 10.0;
        bool hot = false; // drawn in the hover colour
        Handle(AIS_Shape) object;
    };
    int arrowAt(const QPointF& at) const; // -1: none
    // Where the pointer is along an arrow's line (a length), if the view does not look along it.
    std::optional<double> along(const Arrow& arrow, const QPointF& at) const;
    void draw(int arrow);

    QPointer<render::OcctViewer> m_viewer;
    render::ViewerInput* m_previous; // the view's input before: it gets what the handle does not take
    std::vector<Arrow> m_arrows;
    int m_hover = -1;
    int m_dragging = -1;
    double m_grab = 0.0; // where along the line it was grabbed, less the value then
    QPointF m_pressed;
    double m_startValue = 0.0;
};

// The handle on `viewer` kept in `slot`: made (owned by `owner`) when there is none there for that
// viewer; one for another viewer is deleted first.
LengthHandle* lengthHandle(QPointer<LengthHandle>& slot, render::OcctViewer& viewer, QObject* owner);

} // namespace bl::ui
