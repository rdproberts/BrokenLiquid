#pragma once

#include "doc/BoardShape.h"
#include "ui/electrical/ConnectionMarker.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QTableWidget;

namespace bl::render {
class OcctViewer;
}

namespace bl::ui {

// Says which parts of a board are connectors and which way their wires leave, where the program has it wrong. Arrows on the board
// show it as long as the dialog is open.
class ConnectorsDialog : public QDialog {
    Q_OBJECT
public:
    // `feature`: the board's. `viewer`: where it is shown; it outlives the dialog.
    ConnectorsDialog(const doc::BoardShape& board, const QUuid& feature, render::OcctViewer& viewer, QWidget* parent);
    ~ConnectorsDialog() override;

    const std::map<std::string, doc::BoardWay>& choices() const { return m_board.connectors; }

private:
    void list();
    void showChoice(); // of the rows that are picked
    void choose();
    void mark();
    void clearMarks();

    doc::BoardShape m_board;
    QUuid m_feature;
    render::OcctViewer& m_viewer;
    QTableWidget* m_table;
    QCheckBox* m_all;
    QComboBox* m_way;
    QLabel* m_hint;
    std::vector<Handle(AIS_InteractiveObject)> m_marks;
};

} // namespace bl::ui
