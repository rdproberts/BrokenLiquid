#pragma once

// What the electrical check finds, beside the page of a circuit. It follows every edit while it is shown. A click asks the page to go
// there.

#include "board/CircuitCheck.h"
#include "ui/electrical/FindingsPanel.h"

#include <QPointer>

class QTimer;

namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

class CircuitPanel : public FindingsPanel {
    Q_OBJECT
public:
    CircuitPanel(board::BoardDocument* document, QWidget* parent);

    void refresh(); // at once; otherwise it waits until the edit is done
    void select(board::CircuitFault fault); // the first of that sort, as a click on it does

signals:
    void wanted(const QUuid& page, const QUuid& item); // somebody wants to see it

private:
    void showEvent(QShowEvent* event) override;
    void mark();
    void editRules();

    QPointer<board::BoardDocument> m_document;
    QList<board::CircuitFinding> m_found; // in the order of the rows
    QPushButton* m_mark;
    QTimer* m_wait;
};

// How much each thing weighs, and which pins may meet: `pins` opens it there. True: something was changed.
bool editCircuitRules(QWidget* parent, board::CircuitRules& rules, bool pins = false);

} // namespace bl::ui
