#pragma once

#include <QLabel>
#include <QTimer>

namespace bl::ui {

// A few words beside a button: why what was just pressed did not start. The status bar says it too, but nobody
// looks there after pressing a button up in the command bar. Goes by itself, or at the next click or key.
class Callout : public QLabel {
    Q_OBJECT
public:
    explicit Callout(QWidget* window);

    // Under `beside`, or without one at the top of `area`, in the middle.
    void say(const QString& text, const QWidget* beside, const QWidget* area, int ms = 6000);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QTimer m_time;
};

} // namespace bl::ui
