#pragma once

#include "board/FootprintEdit.h"

class QWidget;
namespace bl::board {
class BoardDocument;
}

namespace bl::ui {
void showFootprintEditor(QWidget* parent, board::BoardDocument* target, bool demo = false);
std::optional<board::Package> packageDialog(QWidget* parent, const board::Package& initial);
} // namespace bl::ui
