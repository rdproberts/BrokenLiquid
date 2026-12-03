#pragma once

#include <QHash>
#include <QKeySequence>
#include <QWidget>

class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace bl::ui {

class CommandRegistry;

// The shortcuts page of Options (PLAN.md 7.6, 7.7): every command with its keys, which can be changed,
// taken away or put back. Nothing takes effect before apply().
class KeyboardPage : public QWidget {
    Q_OBJECT
public:
    KeyboardPage(CommandRegistry& registry, QWidget* parent = nullptr);

    void apply(); // to the commands
    void resetAll();

private:
    void showCurrent();
    void assign(const QKeySequence& keys);
    QTreeWidgetItem* holderOf(const QKeySequence& keys, const QTreeWidgetItem* except) const;
    void setKeys(QTreeWidgetItem* item, const QKeySequence& keys);

    CommandRegistry& m_registry;
    QLineEdit* m_filter;
    QTreeWidget* m_list;
    QKeySequenceEdit* m_edit;
    QPushButton* m_clear;
    QPushButton* m_reset;
    QLabel* m_note;
    QHash<QString, QTreeWidgetItem*> m_items;
};

} // namespace bl::ui
