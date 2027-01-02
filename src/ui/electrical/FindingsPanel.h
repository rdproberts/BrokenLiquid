#pragma once

// A list of what a check has found, beside what it has looked at: in groups, with what to do about the selected one. The checks of
// circuits, wiring and files for a factory all use it. It knows none of them: they give it rows, and hear which one was clicked.

#include <QWidget>

class QCheckBox;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QToolButton;
class QTreeWidget;

namespace bl::ui {

struct FindingRow {
    int group = 0; // rows of a group come one after the other
    QString groupTitle;
    QString key; // what it is known by while the list changes
    QString text, help;
    bool error = true; // otherwise a warning
    QString ignored;   // why it may stay; empty: it counts
};

class FindingsPanel : public QWidget {
    Q_OBJECT
public:
    explicit FindingsPanel(const QString& name, QWidget* parent);

    void setNothing(const QString& text) { m_nothing = text; } // what it says when there is no row
    void setIgnoring(bool on);                                 // whether rows can be ignored
    QToolButton* addTool(const QString& text, const QString& tip); // beside the title
    QPushButton* addButton(const QString& text);                   // below the list

    // What was open, selected and in view stays so.
    void list(QList<FindingRow> rows, const QString& summary);
    const QList<FindingRow>& rows() const { return m_rows; }
    QList<int> selected() const; // their places among all rows, the ignored ones too
    bool choose(int group);      // the first of it, as a click does; false: there is none
    bool showsIgnored() const;
    void showIgnored(bool on);

signals:
    void picked(int row);
    void chosenChanged();
    void ignoreAsked(const QStringList& keys, const QString& reason); // an empty reason: they count again
    void closed();

private:
    void fill();
    void showSelected();
    void ignore();

    QList<FindingRow> m_rows;
    QString m_nothing;
    QHBoxLayout *m_top, *m_buttons;
    QLabel *m_summary, *m_help;
    QTreeWidget* m_list;
    QCheckBox* m_all;
    QPushButton* m_ignore;
};

} // namespace bl::ui
