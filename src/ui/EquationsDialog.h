#pragma once

#include "doc/PartModel.h"

#include <QDialog>

class QLabel;
class QListWidget;
class QPushButton;
class QTableWidget;

namespace bl::ui {

// Tools > Equations (PLAN.md 6.4): global variables and equations that drive sketch dimensions
// and feature values. Values are worked out as you type; the main window applies the list as one
// undoable transaction.
class EquationsDialog : public QDialog {
    Q_OBJECT
public:
    EquationsDialog(const doc::PartModel& model, QWidget* parent = nullptr);

    std::vector<doc::Equation> equations() const; // the rows, empty ones left out

    // Scripting (demos and tests).
    void addEquation(const QString& target, const QString& expression);

private:
    void addRow(const QString& target, const QString& expression);
    void moveRow(int delta);
    void insertName(const QString& name);
    void evaluate();

    doc::PartModel m_model; // a copy to work the equations out on
    QTableWidget* m_table;
    QListWidget* m_values;
    QLabel* m_status;
    QPushButton* m_remove;
    QPushButton* m_up;
    QPushButton* m_down;
    bool m_updating = false;
};

} // namespace bl::ui
