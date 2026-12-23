#pragma once

#include <QAction>
#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QWidget>

#include <functional>

namespace bl::ui {

// Where a shortcut works: anywhere in the window, or while the graphics area has the keyboard (for keys
// that trees and buttons use themselves: arrows, Space, Enter).
enum class KeyScope { Window, Graphics };

// Describes one user command. Every button, menu item, shortcut, search hit and (later) Python
// call goes through a registered command (PLAN.md 6.3).
struct CommandSpec {
    QString id;               // stable id, e.g. "view.fit" - used by scripts and keymaps
    QString label;            // "Zoom to Fit"
    QString tooltip;          // longer description; defaults to label
    QString icon;             // icon name, see Icons.h
    QKeySequence shortcut;    // default shortcut; the user can change it
    KeyScope scope = KeyScope::Window;
    QString category;         // "View", "Features", ...
    QString plannedFor;       // non-empty => not implemented yet; shown disabled with this note
    bool checkable = false;
};

class CommandRegistry : public QObject {
    Q_OBJECT
public:
    explicit CommandRegistry(QWidget* owner);

    // Registers a command. Commands with `plannedFor` set are created disabled.
    QAction* add(const CommandSpec& spec, std::function<void()> handler = {});

    // Takes a command away again (a plugin's).
    void remove(const QString& id);

    QAction* action(const QString& id) const;
    const CommandSpec* spec(const QString& id) const;
    QList<QAction*> actions() const;
    QStringList ids() const { return m_order; }

    // Runs a command by id (as scripts will). Returns false if unknown or disabled.
    bool trigger(const QString& id);

    // The command that is being run; null: none.
    QAction* running() const { return m_running; }

    // The shortcuts the user changed, by command; one without keys was taken away. Also for commands
    // that are added later (plugins).
    void setCustomShortcuts(const QHash<QString, QKeySequence>& shortcuts);
    const QHash<QString, QKeySequence>& customShortcuts() const { return m_custom; }

    // Makes the shortcuts of scope Graphics work in a graphics area.
    void attachGraphics(QWidget* graphics);

    // Last ten unique commands, most recent first.
    QStringList recent() const { return m_recent; }
    QString lastCommand() const { return m_recent.isEmpty() ? QString() : m_recent.front(); }

signals:
    void commandTriggered(const QString& id);

private:
    void noteRecent(const QString& id);
    void applyShortcut(const QString& id);

    QWidget* m_owner;
    QHash<QString, QAction*> m_actions;
    QHash<QString, CommandSpec> m_specs;
    QStringList m_order;
    QPointer<QAction> m_running;
    QStringList m_recent;
    QHash<QString, QKeySequence> m_custom;
    QList<QPointer<QWidget>> m_graphics;
};

} // namespace bl::ui
