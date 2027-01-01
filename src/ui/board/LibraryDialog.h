#pragma once

#include <QString>

class QWidget;
namespace bl::board {
class BoardDocument;
}

namespace bl::ui {
void showLibraryReview(QWidget* parent, board::BoardDocument* target, const QString& demo = {});
} // namespace bl::ui
