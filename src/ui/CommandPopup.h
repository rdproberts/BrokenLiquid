#pragma once

#include <QHash>
#include <QList>
#include <QStringList>
#include <QWidget>

class QGridLayout;
class QHBoxLayout;
class QToolButton;

namespace bl::ui {

class CommandRegistry;

// Rows of command buttons that pop up at the pointer (PLAN.md 7.6): the Quick Bar and the view
// orientations. One click runs a command and closes it; so do Esc, the key that opened it and a click
// elsewhere. Arrow keys and Enter work too.
class CommandPopup : public QWidget {
    Q_OBJECT
public:
    CommandPopup(CommandRegistry& registry, const QKeySequence& opener, QWidget* parent);

    // Unknown commands are left out, disabled ones are shown greyed. `labels`: text under the icons.
    void addRow(const QStringList& ids, bool labels = false);
    bool isEmpty() const { return m_buttons.isEmpty(); }
    void popupAt(const QPoint& global); // the first row under the pointer, all of it on the screen

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void move(int rows, int columns);

    CommandRegistry& m_registry;
    QKeySequence m_opener;
    QGridLayout* m_grid;
    QList<QList<QToolButton*>> m_rows;
    QList<QToolButton*> m_buttons;
};

// A few commands for what was just selected, beside the pointer (PLAN.md 3.2). It takes no focus and
// goes away when the pointer does, or with the next click elsewhere.
class ContextToolbar : public QWidget {
    Q_OBJECT
public:
    ContextToolbar(CommandRegistry& registry, QWidget* viewport);

    void showAt(const QPoint& pos, const QStringList& ids); // in the viewport; no commands: hides

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    CommandRegistry& m_registry;
    QWidget* m_viewport;
    QHBoxLayout* m_layout;
};

} // namespace bl::ui
