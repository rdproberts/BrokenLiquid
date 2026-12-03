#include "ui/CommandPopup.h"

#include "ui/CommandRegistry.h"
#include "ui/Theme.h"

#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>
#include <QToolButton>

#include <algorithm>

namespace bl::ui {
namespace {

void paintCard(QWidget* widget, int alpha) {
    QPainter p(widget);
    p.setRenderHint(QPainter::Antialiasing);
    const bool dark = currentTheme() == ThemeKind::Dark;
    QPainterPath path;
    path.addRoundedRect(QRectF(widget->rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    p.fillPath(path, dark ? QColor(30, 35, 42, alpha) : QColor(255, 255, 255, alpha));
    p.setPen(QPen(dark ? QColor(255, 255, 255, 60) : QColor(31, 58, 90, 90), 1));
    p.drawPath(path);
}

QToolButton* buttonFor(QAction* action, QWidget* parent) {
    auto* b = new QToolButton(parent);
    b->setObjectName(QStringLiteral("HudButton"));
    b->setAutoRaise(true);
    b->setIconSize(QSize(24, 24));
    b->setIcon(action->icon());
    b->setText(action->text().remove(QChar(0x2026)));
    b->setToolTip(action->toolTip());
    b->setAccessibleName(action->text());
    b->setEnabled(action->isEnabled());
    return b;
}

} // namespace

CommandPopup::CommandPopup(CommandRegistry& registry, const QKeySequence& opener, QWidget* parent)
    : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), m_registry(registry), m_opener(opener),
      m_grid(new QGridLayout(this)) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    m_grid->setContentsMargins(6, 6, 6, 6);
    m_grid->setSpacing(2);
}

void CommandPopup::addRow(const QStringList& ids, bool labels) {
    QList<QToolButton*> row;
    for (const QString& id : ids) {
        QAction* action = m_registry.action(id);
        if (!action) {
            continue;
        }
        QToolButton* b = buttonFor(action, this);
        if (labels) {
            b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            b->setMinimumWidth(70);
        }
        connect(b, &QToolButton::clicked, this, [this, id] {
            CommandRegistry& registry = m_registry;
            close();
            QTimer::singleShot(0, &registry, [&registry, id] { registry.trigger(id); });
        });
        m_grid->addWidget(b, static_cast<int>(m_rows.size()), static_cast<int>(row.size()));
        row << b;
    }
    if (!row.isEmpty()) {
        m_rows << row;
        m_buttons << row;
    }
}

void CommandPopup::popupAt(const QPoint& global) {
    adjustSize();
    QPoint at = global - QPoint(width() / 2, 24);
    if (const QScreen* screen = QGuiApplication::screenAt(global)) {
        const QRect room = screen->availableGeometry();
        at.setX(std::clamp(at.x(), room.left(), std::max(room.left(), room.right() - width())));
        at.setY(std::clamp(at.y(), room.top(), std::max(room.top(), room.bottom() - height())));
    }
    QWidget::move(at);
    show();
    setFocus();
}

void CommandPopup::move(int rows, int columns) {
    int r = 0, c = 0;
    bool on = false;
    for (int i = 0; i < m_rows.size(); ++i) {
        for (int k = 0; k < m_rows[i].size(); ++k) {
            if (m_rows[i][k]->hasFocus()) {
                r = i;
                c = k;
                on = true;
            }
        }
    }
    const int total = static_cast<int>(m_buttons.size());
    for (int tries = 0; tries < total; ++tries) { // past the ones that cannot run now
        if (on) {
            r = (r + rows + static_cast<int>(m_rows.size())) % static_cast<int>(m_rows.size());
            const int size = static_cast<int>(m_rows[r].size());
            c = rows != 0 ? std::min(c, size - 1) : (c + columns + size) % size;
        }
        on = true;
        if (m_rows[r][c]->isEnabled()) {
            m_rows[r][c]->setFocus();
            return;
        }
        if (rows == 0 && columns == 0) {
            return;
        }
    }
}

void CommandPopup::keyPressEvent(QKeyEvent* event) {
    if (m_rows.isEmpty() || QKeySequence(event->keyCombination()) == m_opener) {
        close();
        return;
    }
    switch (event->key()) {
    case Qt::Key_Left: move(0, -1); return;
    case Qt::Key_Right: move(0, 1); return;
    case Qt::Key_Up: move(-1, 0); return;
    case Qt::Key_Down: move(1, 0); return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        for (QToolButton* b : m_buttons) {
            if (b->hasFocus()) {
                b->click();
                return;
            }
        }
        return;
    default: QWidget::keyPressEvent(event); // Esc closes a popup
    }
}

void CommandPopup::paintEvent(QPaintEvent*) { paintCard(this, 245); }

ContextToolbar::ContextToolbar(CommandRegistry& registry, QWidget* viewport)
    : QWidget(viewport), m_registry(registry), m_viewport(viewport), m_layout(new QHBoxLayout(this)) {
    setAttribute(Qt::WA_TranslucentBackground);
    m_layout->setContentsMargins(4, 2, 4, 2);
    m_layout->setSpacing(1);
    viewport->installEventFilter(this);
    hide();
}

void ContextToolbar::showAt(const QPoint& pos, const QStringList& ids) {
    while (QLayoutItem* item = m_layout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater(); // it may be the one that was clicked
        }
        delete item;
    }
    for (const QString& id : ids) {
        QAction* action = m_registry.action(id);
        if (!action || !action->isEnabled()) {
            continue;
        }
        QToolButton* b = buttonFor(action, this);
        b->setIconSize(QSize(20, 20));
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, [this, id] {
            hide();
            m_registry.trigger(id);
        });
        m_layout->addWidget(b);
    }
    if (m_layout->isEmpty()) {
        hide();
        return;
    }
    adjustSize();
    // Up and to the right, off what was clicked.
    QPoint at = pos + QPoint(18, -height() - 18);
    at.setX(std::clamp(at.x(), 4, std::max(4, m_viewport->width() - width() - 4)));
    at.setY(at.y() < 44 ? pos.y() + 22 : at.y()); // not over the View HUD
    QWidget::move(at);
    show();
    raise();
}

bool ContextToolbar::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_viewport && isVisible()) {
        switch (event->type()) {
        case QEvent::MouseMove: {
            const QPoint p = static_cast<QMouseEvent*>(event)->position().toPoint();
            if (!geometry().adjusted(-110, -110, 110, 110).contains(p)) {
                hide();
            }
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::Wheel:
        case QEvent::Resize:
        case QEvent::Hide: hide(); break;
        default: break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ContextToolbar::paintEvent(QPaintEvent*) { paintCard(this, 235); }

} // namespace bl::ui
