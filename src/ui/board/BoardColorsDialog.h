#pragma once

#include "board/Layout.h"

#include <QDialog>

namespace bl::ui {

// The colours of a board's solder mask and of the print on it, and whether the mask covers the vias, with a picture of what that
// looks like together.
class BoardColorsDialog : public QDialog {
    Q_OBJECT
public:
    BoardColorsDialog(const board::Stack& stack, QWidget* parent);

    QColor mask() const { return m_mask; }
    QColor print() const { return m_print; }
    bool openVias() const { return m_openVias; }

private:
    QWidget* choices(QColor& color, const QList<std::pair<QString, QColor>>& usual);

    QColor m_mask, m_print;
    bool m_openVias;
    QWidget* m_picture;
};

} // namespace bl::ui
