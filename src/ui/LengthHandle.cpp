#include "ui/LengthHandle.h"

#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <AIS_InteractiveContext.hxx>
#include <Graphic3d_Camera.hxx>
#include <Quantity_Color.hxx>
#include <TopoDS_Compound.hxx>
#include <V3d_View.hxx>
#include <gp_Pln.hxx>

#include <QMouseEvent>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

const Quantity_Color kArrow(0.10, 0.45, 0.85, Quantity_TOC_sRGB);
const Quantity_Color kHover(0.98, 0.62, 0.10, Quantity_TOC_sRGB);
constexpr double kReach = 10.0; // pixels from an arrow that still grab it

// Distance from p to the segment a-b.
double toSegment(const QPointF& p, const QPointF& a, const QPointF& b) {
    const QPointF ab = b - a;
    const double length2 = QPointF::dotProduct(ab, ab);
    const double t = length2 > 0.0 ? std::clamp(QPointF::dotProduct(p - a, ab) / length2, 0.0, 1.0) : 0.0;
    const QPointF d = p - (a + ab * t);
    return std::hypot(d.x(), d.y());
}

// A round step for a drag at this zoom: about four pixels, as 1, 2 or 5 times a power of ten.
double stepFor(double pixel) {
    const double raw = std::max(1e-6, 4.0 * pixel);
    const double ten = std::pow(10.0, std::floor(std::log10(raw)));
    for (const double m : {1.0, 2.0, 5.0}) {
        if (m * ten >= raw) {
            return m * ten;
        }
    }
    return 10.0 * ten;
}

// An arrow 1 long from the origin up Z; each arrow is this one moved and scaled, so moving one is
// cheap (nothing is meshed again).
const TopoDS_Shape& unitArrow() {
    static const TopoDS_Shape shape = [] {
        constexpr double shaft = 0.72;
        BRep_Builder builder;
        TopoDS_Compound arrow;
        builder.MakeCompound(arrow);
        builder.Add(arrow, BRepPrimAPI_MakeCylinder(gp_Ax2(gp::Origin(), gp::DZ()), 0.025, shaft).Shape());
        builder.Add(arrow, BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(0, 0, shaft), gp::DZ()), 0.08, 0.0, 1.0 - shaft).Shape());
        return TopoDS_Shape(arrow);
    }();
    return shape;
}

} // namespace

LengthHandle::LengthHandle(render::OcctViewer& viewer, QObject* parent)
    : QObject(parent), m_viewer(&viewer), m_previous(viewer.input()) {
    m_viewer->setInput(this);
}

LengthHandle::~LengthHandle() {
    if (!m_viewer) {
        return; // the view went first
    }
    hideAll();
    if (m_viewer->input() == this) {
        m_viewer->setInput(m_previous);
    }
    if (m_hover >= 0) {
        m_viewer->unsetCursor();
    }
}

void LengthHandle::show(int arrow, const gp_Ax1& line, double value, double size) {
    if (arrow < 0) {
        return;
    }
    if (arrow >= static_cast<int>(m_arrows.size())) {
        m_arrows.resize(arrow + 1);
    }
    Arrow& a = m_arrows[arrow];
    a.shown = true;
    a.line = line;
    a.value = value;
    a.size = std::max(size, 1e-3);
    draw(arrow);
}

void LengthHandle::hide(int arrow) {
    if (arrow < 0 || arrow >= static_cast<int>(m_arrows.size())) {
        return;
    }
    Arrow& a = m_arrows[arrow];
    a.shown = false;
    if (!a.object.IsNull() && m_viewer) {
        m_viewer->removeTemporary(a.object);
    }
    a.object.Nullify();
    if (m_dragging == arrow) {
        m_dragging = -1;
    }
}

void LengthHandle::hideAll() {
    for (int i = 0; i < static_cast<int>(m_arrows.size()); ++i) {
        hide(i);
    }
}

void LengthHandle::draw(int arrow) {
    Arrow& a = m_arrows[arrow];
    if (!m_viewer) {
        return;
    }
    if (!a.shown) {
        if (!a.object.IsNull()) {
            m_viewer->removeTemporary(a.object);
            a.object.Nullify();
        }
        return;
    }
    const gp_Dir d = a.line.Direction();
    gp_Trsf place, scale;
    place.SetDisplacement(gp_Ax3(gp::Origin(), gp::DZ()), gp_Ax3(a.line.Location().Translated(gp_Vec(d) * a.value), d));
    scale.SetScale(gp::Origin(), a.size);
    const bool hot = arrow == m_hover || arrow == m_dragging;
    const Handle(AIS_InteractiveContext)& context = m_viewer->context();
    if (a.object.IsNull() || !context->IsDisplayed(a.object)) { // new, or taken away with the other previews
        if (!a.object.IsNull()) {
            m_viewer->removeTemporary(a.object);
        }
        a.object = new AIS_Shape(unitArrow());
        a.object->SetDisplayMode(AIS_Shaded);
        a.object->SetColor(hot ? kHover : kArrow);
        a.object->SetLocalTransformation(place * scale);
        a.hot = hot;
        m_viewer->showTemporary(a.object, false);
        return;
    }
    a.object->SetLocalTransformation(place * scale);
    if (hot != a.hot) {
        a.hot = hot;
        context->SetColor(a.object, hot ? kHover : kArrow, false);
    }
    m_viewer->redraw();
}

int LengthHandle::arrowAt(const QPointF& at) const {
    if (!m_viewer) {
        return -1;
    }
    int best = -1;
    double nearest = kReach;
    for (int i = 0; i < static_cast<int>(m_arrows.size()); ++i) {
        const Arrow& a = m_arrows[i];
        if (!a.shown) {
            continue;
        }
        const gp_Dir d = a.line.Direction();
        const gp_Pnt foot = a.line.Location().Translated(gp_Vec(d) * a.value);
        const double distance =
            toSegment(at, m_viewer->toWidget(foot), m_viewer->toWidget(foot.Translated(gp_Vec(d) * a.size)));
        if (distance <= nearest) {
            nearest = distance;
            best = i;
        }
    }
    return best;
}

std::optional<std::pair<QPointF, QPointF>> LengthHandle::onScreen(int arrow) const {
    if (!m_viewer || arrow < 0 || arrow >= static_cast<int>(m_arrows.size()) || !m_arrows[arrow].shown) {
        return std::nullopt;
    }
    const Arrow& a = m_arrows[arrow];
    const gp_Vec d(a.line.Direction());
    const gp_Pnt foot = a.line.Location().Translated(d * a.value);
    return std::pair{m_viewer->toWidget(foot), m_viewer->toWidget(foot.Translated(d * a.size))};
}

std::optional<double> LengthHandle::along(const Arrow& arrow, const QPointF& at) const {
    // On the plane through the line that faces the eye most: where the pointer is there, along the line.
    if (!m_viewer) {
        return std::nullopt;
    }
    const gp_Vec d(arrow.line.Direction());
    const gp_Vec eye(m_viewer->view()->Camera()->Direction());
    const gp_Vec normal = d.Crossed(eye.Crossed(d));
    if (normal.Magnitude() < 0.1) {
        return std::nullopt; // looking along it
    }
    const std::optional<gp_Pnt> p = m_viewer->pointOnPlane(at, gp_Pln(arrow.line.Location(), gp_Dir(normal)));
    if (!p) {
        return std::nullopt;
    }
    return gp_Vec(arrow.line.Location(), *p).Dot(d);
}

bool LengthHandle::mousePress(QMouseEvent* event) {
    const int arrow = event->button() == Qt::LeftButton ? arrowAt(event->position()) : -1;
    if (arrow < 0) {
        return m_previous && m_previous->mousePress(event);
    }
    m_dragging = arrow;
    m_pressed = event->position();
    m_startValue = m_arrows[arrow].value;
    const std::optional<double> t = along(m_arrows[arrow], event->position());
    m_grab = t ? *t - m_startValue : 0.0;
    draw(arrow);
    return true;
}

void LengthHandle::mouseMove(QMouseEvent* event) {
    if (m_dragging >= 0) {
        Arrow& a = m_arrows[m_dragging];
        double value = a.value;
        if (const std::optional<double> t = along(a, event->position())) {
            value = *t - m_grab;
        } else if (m_viewer) { // looking along the line: up the screen is along it
            value = m_startValue + (m_pressed.y() - event->position().y()) * m_viewer->pixelSize();
        }
        const double step = stepFor(m_viewer ? m_viewer->pixelSize() : 0.1);
        value = std::round(value / step) * step;
        if (std::abs(value - a.value) > 1e-12) {
            a.value = value;
            draw(m_dragging);
            emit dragged(m_dragging, value); // may show the arrow again, elsewhere
        }
        return;
    }
    const int hover = (event->buttons() & Qt::LeftButton) ? -1 : arrowAt(event->position());
    if (hover != m_hover && m_viewer) {
        const int was = m_hover;
        m_hover = hover;
        if (hover >= 0) {
            m_viewer->setCursor(Qt::SizeAllCursor);
        } else {
            m_viewer->unsetCursor();
        }
        for (const int i : {was, hover}) {
            if (i >= 0 && i < static_cast<int>(m_arrows.size())) {
                draw(i);
            }
        }
    }
    if (m_previous) {
        m_previous->mouseMove(event);
    }
}

bool LengthHandle::mouseRelease(QMouseEvent* event) {
    if (m_dragging >= 0 && event->button() == Qt::LeftButton) {
        const int arrow = m_dragging;
        m_dragging = -1;
        draw(arrow);
        emit released(arrow, m_arrows[arrow].value);
        return true;
    }
    return m_previous && m_previous->mouseRelease(event);
}

bool LengthHandle::mouseDoubleClick(QMouseEvent* event) {
    return arrowAt(event->position()) >= 0 || (m_previous && m_previous->mouseDoubleClick(event));
}

bool LengthHandle::ownsButtons() const {
    return m_dragging >= 0 || m_hover >= 0 || (m_previous && m_previous->ownsButtons());
}

void LengthHandle::viewChanged() {
    if (m_previous) {
        m_previous->viewChanged();
    }
}

LengthHandle* lengthHandle(QPointer<LengthHandle>& slot, render::OcctViewer& viewer, QObject* owner) {
    if (slot && slot->viewer() != &viewer) {
        delete slot.data();
    }
    if (!slot) {
        slot = new LengthHandle(viewer, owner);
    }
    return slot;
}

} // namespace bl::ui
