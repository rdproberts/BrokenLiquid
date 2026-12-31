#pragma once

#include "board/Layout.h"

#include <QDialog>

namespace bl::ui {

// The colours of a board's solder mask and of the print on it, with a picture of what they look like together.
class BoardColorsDialog : public QDialog {
    Q_OBJECT
public:
    BoardColorsDialog(const board::Stack& stack, QWidget* parent);

    QColor mask() const { return m_mask; }
    QColor print() const { return m_print; }

private:
    QWidget* choices(QColor& color, const QList<std::pair<QString, QColor>>& usual);

    QColor m_mask, m_print;
    QWidget* m_picture;
};

} // namespace bl::ui
