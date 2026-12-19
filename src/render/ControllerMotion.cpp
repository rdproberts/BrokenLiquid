#include "render/ControllerMotion.h"

#include "render/OcctViewer.h"

#include <algorithm>
#include <cmath>

namespace bl::render {

void moveCamera(Graphic3d_Camera& camera, const gp_Pnt& pivot, const sixaxis::Motion& step) {
    const gp_Dir up = camera.OrthogonalizedUp();
    const gp_Dir right = camera.Direction().Crossed(up);
    const gp_Vec turn = gp_Vec(right) * step.pitch - gp_Vec(up) * step.yaw +
                        gp_Vec(camera.Direction()) * step.roll;
    if (turn.Magnitude() > 1e-12) {
        gp_Trsf rotation;
        rotation.SetRotation(gp_Ax1(pivot, gp_Dir(turn)), turn.Magnitude());
        camera.Transform(rotation);
    }
    if (step.x || step.y) {
        gp_Trsf pan;
        pan.SetTranslation((gp_Vec(right) * -step.x + gp_Vec(up) * -step.y) * camera.ViewDimensions().Y());
        camera.Transform(pan);
    }
    if (step.zoom) camera.SetScale(std::clamp(camera.Scale() * std::exp(-step.zoom), 1e-6, 1e10));
}

void OcctViewer::navigate(const sixaxis::Motion& step, bool first) {
    if (!m_glReady) return;
    if (first) pushViewState();
    const bool turns = step.pitch || step.yaw || step.roll;
    moveCamera(*m_view->Camera(), turns ? GravityPoint(m_context, m_view) : gp_Pnt(), step);
    m_view->ZFitAll();
    redraw();
}

} // namespace bl::render
