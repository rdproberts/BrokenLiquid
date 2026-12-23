#include "ui/Callout.h"

#include <QAccessible>
#include <QApplication>
#include <QEvent>

#include <algorithm>

namespace bl::ui {

Callout::Callout(QWidget* window) : QLabel(window) {
    setObjectName(QStringLiteral("Callout"));
    setWordWrap(true);
    setContentsMargins(10, 6, 10, 6);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    m_time.setSingleShot(true);
    connect(&m_time, &QTimer::timeout, this, &QWidget::hide);
    qApp->installEventFilter(this);
    hide();
}

void Callout::say(const QString& text, const QWidget* beside, const QWidget* area, int ms) {
    QWidget* window = parentWidget();
    const int margin = 6;
    setText(text);
    ensurePolished(); // the theme's font and frame
    const int wide = std::min({fontMetrics().horizontalAdvance(text) + 28, 340, window->width() - 2 * margin});
    const QRect lines = fontMetrics().boundingRect(QRect(0, 0, wide - 24, 1000), Qt::TextWordWrap, text);
    resize(wide, lines.height() + 16);
    const QWidget* by = beside ? beside : area ? area : window;
    const QRect at(by->mapTo(window, QPoint(0, 0)), by->size());
    QPoint corner = beside ? at.bottomLeft() + QPoint(0, 3) : QPoint(at.center().x() - wide / 2, at.top() + 44);
    corner.setX(std::clamp(corner.x(), margin, std::max(margin, window->width() - wide - margin)));
    corner.setY(std::clamp(corner.y(), margin, std::max(margin, window->height() - height() - margin)));
    move(corner);
    raise();
    show();
    m_time.start(ms);
    QAccessibleEvent said(this, QAccessible::Alert);
    QAccessible::updateAccessibility(&said);
}

bool Callout::eventFilter(QObject* watched, QEvent* event) {
    if (isVisible() && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::KeyPress ||
                        event->type() == QEvent::Wheel)) {
        hide();
    }
    return QLabel::eventFilter(watched, event);
}

} // namespace bl::ui
