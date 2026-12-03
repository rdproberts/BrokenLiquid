#pragma once

#include <QString>
#include <QWidget>

#include <functional>
#include <vector>

class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;

namespace bl::ui {

struct TutorialStep {
    QString title;
    QString text;               // Markdown; may link to commands: [Extrude](command:features.extrude)
    std::function<bool()> done; // whether the user has done it; none: they say so with Next
};

struct Tutorial {
    QString id; // "part"
    QString title;
    std::vector<TutorialStep> steps;
};

// A tutorial beside the model (PLAN.md 7.5): one step at a time, which is ticked off and followed by
// the next one when the user has done it.
class TutorialPanel : public QWidget {
    Q_OBJECT
public:
    explicit TutorialPanel(QWidget* parent = nullptr);

    void start(Tutorial tutorial);
    void check();   // something may have been done
    void advance(); // to the next step now
    bool ticked() const { return m_ticked; }
    const Tutorial& tutorial() const { return m_tutorial; }
    int step() const { return m_step; } // past the last one: at the end
    bool atEnd() const { return m_step >= static_cast<int>(m_tutorial.steps.size()); }

signals:
    void commandRequested(const QString& id); // a link
    void finished(const QString& id);         // the last step was done
    void closeRequested();

private:
    void show(int step);

    Tutorial m_tutorial;
    int m_step = 0;
    bool m_ticked = false; // done, the next one comes in a moment
    QLabel* m_title;
    QProgressBar* m_progress;
    QLabel* m_stepTitle;
    QLabel* m_text;
    QLabel* m_tick;
    QPushButton* m_back;
    QPushButton* m_next;
    QTimer* m_advance;
};

} // namespace bl::ui
