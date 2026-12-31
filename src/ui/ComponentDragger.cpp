#include "ui/ComponentDragger.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Context.h"
#include "assembly/MateGeometry.h"
#include "ui/DocumentView.h"
#include "ui/electrical/ConnectorTools.h"

#include <QApplication>
#include <QMouseEvent>
#include <QToolTip>

#include <numbers>

namespace bl::ui {

bool ComponentDragger::mousePress(QMouseEvent* event) {
    assembly::AssemblyDocument* a = m_view.assembly();
    render::OcctViewer* viewer = m_view.viewer();
    if (event->button() != Qt::LeftButton || (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) || !a ||
        viewer->zoomAreaArmed() || a->dragging()) { // a command's preview is on: clicks only pick
        return false;
    }
    const auto pick = viewer->detectAt(event->position());
    const assembly::Component* c = pick ? a->model().component(m_view.bodyOf(pick->object)) : nullptr;
    if (!c) {
        return false;
    }
    const QString held = assembly::heldInPlace(a->model(), *c);
    const assembly::Drag grip = assembly::gripOn(a->model(), c->id, pick->point.Transformed(c->shown().Inverted()), true);
    if (assembly::freedomOf(a->model(), grip) == 0 || !held.isEmpty()) {
        if (m_refused) {
            m_refused(!held.isEmpty() ? held
                      : c->fixed ? QObject::tr("%1 is fixed: Float it in the Assembly Tree to move it.").arg(c->name)
                               : QObject::tr("%1 is fully held by its mates.").arg(c->name));
        }
        return false;
    }
    m_component = c->id;
    m_pressed = m_last = event->position();
    m_moving = false;
    m_grabbed = grip.local; // where it is shown, exploded or not
    m_inside = grip.inside;
    const gp_Dir towardsEye = viewer->view()->Camera()->Direction().Reversed();
    m_plane = gp_Pln(pick->point, towardsEye);
    return true;
}

void ComponentDragger::mouseMove(QMouseEvent* event) {
    assembly::AssemblyDocument* a = m_view.assembly();
    if (m_component.isNull() || !a || !(event->buttons() & Qt::LeftButton)) {
        return;
    }
    if (!m_moving && (event->position() - m_pressed).manhattanLength() < QApplication::startDragDistance()) {
        return;
    }
    m_moving = true;
    render::OcctViewer* viewer = m_view.viewer();
    if (m_mode == Mode::Move) {
        if (const auto to = viewer->pointOnPlane(event->position(), m_plane)) {
            // Moved by an exploded view, it is shown that far from where its placement puts it.
            const assembly::Component* c = a->model().component(m_component);
            const gp_Vec exploded = c ? c->exploded : gp_Vec();
            a->drag({m_component, m_grabbed, to->Translated(-exploded), m_plane.Axis().Direction(), {}, m_inside});
        }
        return;
    }
    // Half a turn for a drag across about 400 pixels, about the view's axes, like turning the view.
    const assembly::Component* c = a->model().component(m_component);
    if (!c || !c->part) {
        return;
    }
    const QPointF by = event->position() - m_last;
    m_last = event->position();
    constexpr double kPerPixel = std::numbers::pi / 400.0;
    const assembly::Component* inner = c->assembly ? c->assembly->component(m_inside) : nullptr;
    const assembly::Extent e = assembly::extentOf(inner && inner->part ? *inner->part : *c->part);
    const gp_Trsf at = inner ? c->placement.trsf() * inner->placement.trsf() : c->placement.trsf();
    const gp_Pnt middle = gp_Pnt(e.middle.x(), e.middle.y(), e.middle.z()).Transformed(at);
    const gp_Dir up = viewer->view()->Camera()->OrthogonalizedUp();
    const gp_Dir right = viewer->view()->Camera()->Direction().Crossed(up);
    gp_Trsf aboutUp, aboutRight;
    aboutUp.SetRotation(gp_Ax1(middle, up), by.x() * kPerPixel);
    aboutRight.SetRotation(gp_Ax1(middle, right), by.y() * kPerPixel);
    a->turn(m_component, aboutRight * aboutUp, m_inside);
}

bool ComponentDragger::mouseRelease(QMouseEvent* event) {
    if (m_component.isNull() || event->button() != Qt::LeftButton) {
        return false;
    }
    const auto moving = m_component;
    m_component = {};
    if (m_moving) {
        m_moving = false;
        if (assembly::AssemblyDocument* a = m_view.assembly()) {
            QString why;
            if (m_mode != Mode::Move || event->modifiers() || !dropPlug(m_view, moving, event->position(), why)) {
                a->endDrag(m_mode == Mode::Move ? QObject::tr("Move Component") : QObject::tr("Rotate Component"));
            }
            if (!why.isEmpty() && m_refused) {
                m_refused(why);
            } else if (!why.isEmpty()) {
                QToolTip::showText(event->globalPosition().toPoint(), why, m_view.viewer());
            }
        }
    } else {
        m_view.viewer()->click(event->position(), event->modifiers());
    }
    return true;
}

bool ComponentDragger::mouseDoubleClick(QMouseEvent*) { return false; }

bool ComponentDragger::cancel() {
    if (m_component.isNull()) {
        return false;
    }
    m_component = {};
    const bool was = m_moving;
    m_moving = false;
    if (was && m_view.assembly()) {
        m_view.assembly()->cancelDrag();
    }
    return was;
}

} // namespace bl::ui
