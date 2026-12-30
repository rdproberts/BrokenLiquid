#pragma once

// A table to type in, as people know it from spreadsheets: sorting, a filter, finding, filling down, copying and pasting blocks,
// and typing into all selected cells of a column at once. The connection table and the parts table are made with it.

#include <QAbstractTableModel>
#include <QLabel>
#include <QMap>
#include <QSortFilterProxyModel>
#include <QTableView>

#include <functional>

class QBoxLayout;
class QLineEdit;

namespace bl::ui {

using CellEdits = QMap<int, QMap<int, QString>>; // by row and column of the model

// What a TableGrid shows. All edits come as one block, to be one undo step.
class TableRows : public QAbstractTableModel {
public:
    TableRows(QLabel* message, QObject* parent) : QAbstractTableModel(parent), status(message) {}

    virtual void apply(const CellEdits& edits) = 0;
    virtual bool pending() const { return false; } // something typed is not taken yet
    virtual void discard() {}                      // that
    virtual void remove(const QSet<int>& /*rows*/) {}
    virtual int spare() const { return 0; } // rows at the end where new ones are typed: always there, and always last
    virtual bool undo() { return false; }   // the last edit, where the table has a history of its own
    virtual bool matches(int row, const QString& filter) const; // some cell has the text
    virtual int compare(const QModelIndex& a, const QModelIndex& b) const; // for sorting
    virtual QString tooWide() const { return tr("The block is too wide. Start further left."); }

    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

    QLabel* status;
    std::function<QModelIndexList(QModelIndex)> selection; // the selected cells of its column, if it is one of them
};

class TableFilter : public QSortFilterProxyModel {
public:
    TableFilter(TableRows* rows, QObject* parent);
    void setText(const QString& text);
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;
    bool lessThan(const QModelIndex& a, const QModelIndex& b) const override;

private:
    TableRows* m_rows;
    QString m_text;
};

// Works in the rows as they are shown, and asks the model for its own only when a block is applied.
class TableGrid : public QTableView {
public:
    TableGrid(TableRows* rows, QWidget* parent);

    void copy();
    void paste();
    void fill(bool clear); // the top cell of each selected range into those below it, or nothing into all of them
    void removeRows();
    void find(const QString& query);
    QSet<int> chosenRows() const; // of the model

    TableRows* const rows;
    TableFilter* const filter;
    QLineEdit* search = nullptr;

protected:
    bool event(QEvent* event) override;
};

// The fields to filter and to find in, and the button to fill down.
void addTableTools(TableGrid* grid, QBoxLayout* bar, const QString& filterHint);

} // namespace bl::ui
