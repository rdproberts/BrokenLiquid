#pragma once

#include "core/SixAxis.h"

#include <Graphic3d_Camera.hxx>

namespace bl::render {

// Independent of the window so recorded input can drive a camera in tests.
void moveCamera(Graphic3d_Camera& camera, const gp_Pnt& pivot, const sixaxis::Motion& step);

} // namespace bl::render
