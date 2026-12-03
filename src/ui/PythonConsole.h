#pragma once

#include <QLineEdit>
#include <QStringList>
#include <QWidget>

class QLabel;
class QPlainTextEdit;

namespace bl::ui {

// The line the console is typed into: history with Up and Down, Tab for names.
class ConsoleInput : public QLineEdit {
    Q_OBJECT
public:
    explicit ConsoleInput(QWidget* parent = nullptr);

    void remember(const QString& line);

signals:
    void pasted(const QStringList& lines); // several lines at once
    void completionRequested(const QString& text);
    void abandoned(); // Escape

protected:
    bool event(QEvent* event) override; // Tab, Escape
    void keyPressEvent(QKeyEvent* event) override;

private:
    QStringList m_history;
    qsizetype m_at = 0; // in the history; its size: the new line
    QString m_typed;    // the new line, while looking through the history
};

// The Python Console (PLAN.md 6.11): what scripts print, and a line to type statements into.
class PythonConsole : public QWidget {
    Q_OBJECT
public:
    explicit PythonConsole(QWidget* parent = nullptr);

    void write(const QString& text, bool error);
    void clear();
    void focusInput();
    void setMore(bool more); // the statement goes on: "..." and the indentation of the line before
    void showCompletions(const QStringList& names);

signals:
    void lineEntered(const QString& line);
    void statementAbandoned();
    void completionRequested(const QString& text);
    void runScriptRequested();
    void guideRequested();

private:
    void enter(const QString& line);

    QPlainTextEdit* m_output;
    QLabel* m_prompt;
    ConsoleInput* m_input;
    QString m_last; // the line entered last
};

} // namespace bl::ui
