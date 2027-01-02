#pragma once

#include "board/BoardDocument.h"
#include "board/PartsList.h"

#include <QDialog>
#include <QHash>

#include <functional>

class QCheckBox;
class QLabel;
class QPushButton;
class QToolButton;

namespace bl::ui {

class PartsRows;
class TableGrid;

// All parts of a circuit in one table: what the parts list says, and the place to change it for several parts at once. The page
// behind shows each change at once; OK makes one undo step of them.
class PartsDialog : public QDialog {
    Q_OBJECT
public:
    // `show`: selects these components on the page behind.
    PartsDialog(board::BoardDocument& document, std::function<void(const QList<QUuid>&)> show, QWidget* parent);
    ~PartsDialog() override;

    TableGrid* table() const { return m_grid; }
    void group(bool on); // the same parts in one row
    void choose(const QSet<QUuid>& components); // their rows, and goes to the first of them
    void done(int result) override;

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void refresh(); // what is told below the table, after a change
    void showColumns(); // in the menu
    void putOnPage();
    void exportCsv();
    void keepSelection(const QSet<QUuid>& components, const QUuid& current, int column);

    board::BoardDocument& m_document;
    std::function<void(const QList<QUuid>&)> m_show;
    PartsRows* m_rows;
    TableGrid* m_grid;
    QCheckBox* m_group;
    QToolButton* m_columns;
    QLabel* m_status;
    QLabel* m_remarks;
    QPushButton* m_put;
    bool m_quiet = false; // the selection is only put back
};

} // namespace bl::ui
