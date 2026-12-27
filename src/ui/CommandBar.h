#pragma once

#include <QStringList>
#include <QWidget>

class QTabBar;
class QStackedWidget;

namespace bl::ui {

class CommandRegistry;

// The Command Bar (PLAN.md 7.2): tabs of large icon+label buttons, grouped and separated,
// with optional flyout buttons. Content depends on the document type. The buttons a narrow window has no
// room for are in a menu at the right end.
class CommandBar : public QWidget {
    Q_OBJECT
public:
    explicit CommandBar(CommandRegistry& registry, QWidget* parent = nullptr);

    int addTab(const QString& title);
    // Adds a group of command buttons to a tab. Ids that are not registered are skipped.
    void addGroup(int tab, const QStringList& commandIds);
    // Adds one button whose arrow opens the other commands; clicking it runs the first command.
    void addFlyout(int tab, const QString& title, const QStringList& commandIds);

    // These commands move into More last when space is tight.
    void prefer(int tab, const QStringList& ids);
    void setCurrentTab(int index);
    // Shows or hides a tab (tabs for another document type); a hidden current tab gives way to the first shown one.
    void setTabVisible(int index, bool visible);
    void clearTabs();

private:
    void addSeparatorIfNeeded(int tab);

    CommandRegistry& m_registry;
    QTabBar* m_tabs;
    QStackedWidget* m_pages;
};

} // namespace bl::ui
