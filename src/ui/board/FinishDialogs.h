#pragma once

#include "assembly/AssemblyExchange.h"

class QWidget;
namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

void showFitCheck(QWidget* parent, board::BoardDocument& board);
bool prepareFinishedExport(QWidget* parent, const board::BoardDocument* board,
                           const assembly::AssemblyModel* model, kernel::ExportFormat format, bool exploded,
                           assembly::AssemblyExport& out);

} // namespace bl::ui
