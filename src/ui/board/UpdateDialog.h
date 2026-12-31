#pragma once

#include "board/BoardDocument.h"
#include "board/LayoutUpdate.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace bl::ui {

class LayoutView;

// What the circuit and the layout say differently, as one list with a box for each line. The board behind shows what it will be
// like with those that are ticked, and what the current line is about. To compare, the same without boxes.
class UpdateDialog : public QDialog {
    Q_OBJECT
public:
    enum class Mode { Update, Compare };
    static constexpr int kUpdate = 2; // what exec() returns when somebody goes on from the comparison

    UpdateDialog(board::BoardDocument& document, LayoutView& view, Mode mode, QWidget* parent);
    ~UpdateDialog() override;

    const board::LayoutUpdate::Result& result() const { return m_result; }
    bool goTo(board::LayoutDifference::Kind kind); // the first line of a kind; false: there is none
    void takeTracks(bool on);
    void done(int result) override;

private:
    QTreeWidgetItem* current() const; // a line; null: none, or a heading
    const board::LayoutDifference& of(const QTreeWidgetItem* line) const;
    void fill();
    void work(bool last = false); // `last`: as it will be recorded
    void look(); // at what the current line is about

    board::BoardDocument& m_document;
    LayoutView& m_view;
    Mode m_mode;
    board::LayoutUpdate m_update;
    board::LayoutUpdate::Result m_result;
    QTreeWidget* m_list;
    QLabel* m_note;
    QLabel* m_status;
    QCheckBox* m_tracks;
    QPushButton* m_ok;
    QTimer* m_wait; // until all boxes of a heading are ticked
    QString m_kept; // a part that is gone and is looked at: it stays in the picture
};

} // namespace bl::ui
