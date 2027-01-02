#pragma once

#include "board/FootprintEdit.h"

class QWidget;

namespace bl::ui {
void pickModel(QWidget* parent, board::FootprintEdit& edit, bool generate);
void refreshMountedModel(QWidget* parent, board::FootprintEdit& edit);
void exampleModel(board::FootprintEdit& edit); // for the demos
void pickExample(QWidget* parent);
void saveMountedPart(QWidget* parent, const board::FootprintEdit& edit);
} // namespace bl::ui
