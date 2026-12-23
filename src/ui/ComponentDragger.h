#pragma once

#include "render/OcctViewer.h"

#include <QPointF>
#include <QUuid>

#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <functional>

namespace bl::ui {

class DocumentView;

// Moves an assembly's components with the mouse (PLAN.md 6.8): pressing on a component that can
// still move and dragging pulls the point grabbed along, as far as the mates allow; in Rotate mode it
// turns the component about its middle. Without a drag a press selects as usual, and so does
// everything else (fixed components, box select).
class ComponentDragger : public render::ViewerInput {
public:
    enum class Mode { Move, Rotate };
    explicit ComponentDragger(DocumentView& view) : m_view(view) {}

    Mode mode() const { return m_mode; }
    void setMode(Mode mode) { m_mode = mode; }
    bool dragging() const { return m_moving; }
    // Told when a press lands on a component that cannot move (its message for the status bar).
    void setRefused(std::function<void(const QString&)> refused) { m_refused = std::move(refused); }

    bool mousePress(QMouseEvent* event) override;
    void mouseMove(QMouseEvent* event) override;
    bool mouseRelease(QMouseEvent* event) override;
    bool mouseDoubleClick(QMouseEvent* event) override;
    bool ownsButtons() const override { return !m_component.isNull(); }

    // Puts a drag going on back (Esc); returns whether there was one.
    bool cancel();

private:
    DocumentView& m_view;
    Mode m_mode = Mode::Move;
    QUuid m_component; // pressed on; null: nothing
    bool m_moving = false;
    QPointF m_pressed;
    QPointF m_last;
    QUuid m_inside;   // ... and of a flexible sub-assembly that component of it, if it moves
    gp_Pnt m_grabbed; // in the component's part coordinates, or that one's
    gp_Pln m_plane;   // through the point grabbed, facing the eye: where the pointer moves it
    std::function<void(const QString&)> m_refused;
};

} // namespace bl::ui
