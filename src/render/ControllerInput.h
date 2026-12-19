#pragma once

#include "core/SixAxis.h"

#include <QObject>
#include <functional>

namespace bl::render {

using ControllerEvent = std::function<void(const sixaxis::State&)>;

// The listener lives as long as its owner. Unplugging sends a neutral state.
void listenForController(QObject* owner, quintptr window, ControllerEvent receive);

} // namespace bl::render
