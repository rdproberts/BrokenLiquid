#pragma once

#include <QWidget>

class QFrame;
class QLabel;
class QListWidget;
class QVBoxLayout;

namespace bl::ui {

class CommandRegistry;

// Home screen (PLAN.md 7.2): shown in the graphics area when no document is open.
// New / Open, recent files with their pictures, the tutorials, a short "getting around" card and, on
// first run, a setup card.
class HomePage : public QWidget {
    Q_OBJECT
public:
    HomePage(CommandRegistry& registry, QWidget* parent = nullptr);

    void refresh(); // re-reads recent files and first-run state from Settings

signals:
    void openRecentRequested(const QString& path);
    void settingsChanged(); // first-run card applied theme/units

private:
    QWidget* makeActions();
    QWidget* makeFirstRun();
    QWidget* makeLearn();
    QWidget* makeTips();
    QWidget* makeRecent();
    void showRecentMenu(const QPoint& pos);
    void loadPictures();

    CommandRegistry& m_registry;
    QListWidget* m_recent = nullptr;
    QLabel* m_noRecent = nullptr;
    QVBoxLayout* m_learn = nullptr; // the tutorials
    int m_pictureRun = 0;           // pictures of an earlier list are not wanted any more
    QWidget* m_firstRun = nullptr;
};

} // namespace bl::ui
