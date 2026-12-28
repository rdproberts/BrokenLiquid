#pragma once

#include "board/Scene.h"

#include <QImage>

namespace bl::board {

// The scene as the graphics card draws it, painted without one: for computers whose card cannot, and for pictures in files.
// Takes about a tenth of a second for 100,000 shapes in sight.
QImage pictureOf(const Scene& scene, const Look& look, const Camera& camera, QSize pixels);

} // namespace bl::board
