#pragma once

// What the electrical check finds, beside the page of a circuit: in groups, with what to do about the selected one. It follows every
// edit while it is shown. A click asks the page to go there.

#include "board/CircuitCheck.h"

#include <QPointer>
#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;
class QTimer;
class QTreeWidget;

namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

class CircuitPanel : public QWidget {
    Q_OBJECT
public:
    CircuitPanel(board::BoardDocument* document, QWidget* parent);

    void refresh(); // at once; otherwise it waits until the edit is done
    void select(board::CircuitFault fault); // the first of that sort, as a click on it does

signals:
    void picked(const QUuid& page, const QUuid& item);
    void closed();

private:
    void showEvent(QShowEvent* event) override;
    void showSelected();
    QList<board::CircuitFinding> selected() const;
    void ignore();
    void mark();
    void editRules();

    QPointer<board::BoardDocument> m_document;
    QList<board::CircuitFinding> m_shown;
    QLabel *m_summary, *m_help;
    QTreeWidget* m_list;
    QCheckBox* m_all;
    QPushButton *m_ignore, *m_mark;
    QTimer* m_wait;
};

// How much each thing weighs, and which pins may meet: `pins` opens it there. True: something was changed.
bool editCircuitRules(QWidget* parent, board::CircuitRules& rules, bool pins = false);

} // namespace bl::ui
