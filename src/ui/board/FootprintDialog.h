#pragma once

#include "board/FootprintEdit.h"

class QWidget;
namespace bl::board {
class BoardDocument;
}

class QDialog;

namespace bl::ui {
void showFootprintEditor(QWidget* parent, board::BoardDocument* target, bool demo = false, bool fromPart = false);
// Opens one for a correction. `library`: the folder it comes from, where it can go back to; empty: none.
QDialog* editFootprint(QWidget* parent, board::BoardDocument* target, const board::FootprintWork& work,
                       const std::shared_ptr<const electrical::Symbol>& symbol, const QString& library);
std::optional<board::Package> packageDialog(QWidget* parent, const board::Package& initial);
} // namespace bl::ui
