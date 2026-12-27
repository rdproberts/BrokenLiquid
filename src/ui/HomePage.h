#pragma once

#include <QWidget>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace bl::ui {

class CommandRegistry;

// Home screen (PLAN.md 7.2): shown in the graphics area when no document is open.
// New / Open, work with AI, recent files with their pictures, the tutorials, a short "getting around" card and, on
// first run, a setup card.
class HomePage : public QWidget {
    Q_OBJECT
public:
    HomePage(CommandRegistry& registry, QWidget* parent = nullptr);

    void refresh(); // re-reads recent files and first-run state from Settings
    void settingsWereChanged(); // in the options: the first-run card shows them
    void askAi(const QString& text = {}); // opens the AI card, with this in its box

signals:
    void openRecentRequested(const QString& path);
    void settingsChanged(); // first-run card applied theme/units
    void aiPrompt(const QString& text); // to be sent to the model of the Assistant panel
    void aiSetupRequested();            // choose that model

private:
    QWidget* makeActions();
    QWidget* makeAi();
    void showAi(); // its box, or how to get an AI, by what the settings say
    void sendPrompt();
    bool eventFilter(QObject* target, QEvent* event) override;
    QWidget* makeFirstRun();
    void showChoices(); // the first-run card shows what the settings say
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
    QToolButton* m_aiButton = nullptr;
    QWidget* m_ai = nullptr;
    QWidget* m_aiAsk = nullptr;   // with a model: the box to write in
    QWidget* m_aiStart = nullptr; // without: the two ways to get one
    QPlainTextEdit* m_prompt = nullptr;
    QPushButton* m_send = nullptr;
    QLabel* m_aiModel = nullptr;
    QComboBox* m_units = nullptr;
    QComboBox* m_standard = nullptr;
    QComboBox* m_theme = nullptr;
    QCheckBox* m_updates = nullptr;
};

} // namespace bl::ui
