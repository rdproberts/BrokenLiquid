#include "ui/CommandBar.h"

#include "ui/CommandRegistry.h"
#include "ui/Icons.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QMenu>
#include <QStackedWidget>
#include <QStyle>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {
constexpr int kIconSize = 30;

// A command: never narrower than its label needs (what does not fit goes behind the button at the end).
class CommandButton : public QToolButton {
public:
    using QToolButton::QToolButton;
    QSize sizeHint() const override {
        QSize size = QToolButton::sizeHint();
        int needed = 58;
        if (popupMode() == QToolButton::MenuButtonPopup) {
            // With a menu of other commands beside it the style sheet's padding leaves the label no room
            // next to the menu arrow, so the arrow's width is added. A style sheet's style says 0 for it.
            const int arrow = std::max(style()->pixelMetric(QStyle::PM_MenuButtonIndicator, nullptr, this), 16);
            needed = std::max(needed, fontMetrics().horizontalAdvance(text()) + arrow + 24); // and the padding and border
        }
        size.setWidth(std::max(size.width(), needed));
        return size;
    }
    QSize minimumSizeHint() const override { return sizeHint(); }
};

QToolButton* makeButton(QWidget* parent) {
    auto* b = new CommandButton(parent);
    b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    b->setIconSize(QSize(kIconSize, kIconSize));
    b->setAutoRaise(true);
    b->setObjectName(QStringLiteral("CommandButton"));
    return b;
}

// The commands of a tab, side by side. Those that do not fit are in the menu of a button at the end.
class CommandRow : public QWidget {
public:
    explicit CommandRow(QWidget* parent) : QWidget(parent), m_more(new QToolButton(this)) {
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(6, 4, 6, 2);
        row->setSpacing(2);
        row->addWidget(m_more);
        row->addStretch(1);
        m_more->setObjectName(QStringLiteral("CommandBarMore"));
        m_more->setText(QStringLiteral("\u00BB"));
        m_more->setToolTip(CommandBar::tr("More commands (the window is too narrow for them)"));
        m_more->setAccessibleName(CommandBar::tr("More commands"));
        m_more->setAutoRaise(true);
        m_more->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        m_more->setPopupMode(QToolButton::InstantPopup);
        m_more->setMenu(new QMenu(m_more));
        m_more->hide();
        connect(m_more->menu(), &QMenu::aboutToShow, this, [this] { fillMenu(); });
    }

    QHBoxLayout* row() const { return static_cast<QHBoxLayout*>(layout()); }
    // Where the next button goes: before the button for more, and the stretch.
    int end() const { return row()->count() - 2; }

    QSize minimumSizeHint() const override { return {120, QWidget::minimumSizeHint().height()}; }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        fit();
    }
    bool event(QEvent* event) override {
        if (event->type() == QEvent::LayoutRequest && !m_fitting) { // a label or the font changed
            fit();
        }
        return QWidget::event(event);
    }

private:
    QWidget* item(int i) const { return row()->itemAt(i)->widget(); }

    void fit() {
        const QMargins around = row()->contentsMargins();
        const int room = width() - around.left() - around.right();
        const int gap = row()->spacing();
        int all = 0;
        for (int i = 0; i < end(); ++i) {
            all += item(i)->sizeHint().width() + (i ? gap : 0);
        }
        const bool tooMany = all > room;
        int left = tooMany ? room - m_more->sizeHint().width() - gap : room;
        int shown = 0;
        for (; shown < end(); ++shown) {
            left -= item(shown)->sizeHint().width() + (shown ? gap : 0);
            if (left < 0) {
                break;
            }
        }
        if (shown > 0 && shown < end() && !qobject_cast<QToolButton*>(item(shown - 1))) {
            --shown; // a separator with nothing after it
        }
        m_fitting = true;
        for (int i = 0; i < end(); ++i) {
            item(i)->setVisible(i < shown);
        }
        m_more->setVisible(tooMany);
        m_fitting = false;
    }

    void fillMenu() {
        QMenu* menu = m_more->menu();
        menu->clear();
        for (int i = 0; i < end(); ++i) {
            QWidget* widget = item(i);
            if (!widget->isHidden()) {
                continue;
            }
            const auto* button = qobject_cast<QToolButton*>(widget);
            if (!button) {
                menu->addSeparator();
            } else if (QMenu* others = button->menu()) {
                QAction* sub = menu->addMenu(others);
                sub->setText(button->text());
                sub->setIcon(button->icon());
            } else {
                menu->addAction(button->defaultAction());
            }
        }
    }

    QToolButton* m_more;
    bool m_fitting = false;
};
} // namespace

CommandBar::CommandBar(CommandRegistry& registry, QWidget* parent)
    : QWidget(parent), m_registry(registry), m_tabs(new QTabBar(this)), m_pages(new QStackedWidget(this)) {
    setObjectName(QStringLiteral("CommandBar"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_pages->setObjectName(QStringLiteral("CommandBarPages"));
    m_tabs->setObjectName(QStringLiteral("CommandBarTabs"));
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);

    layout->addWidget(m_pages);
    layout->addWidget(m_tabs); // tabs below the buttons, like the familiar CAD layout

    connect(m_tabs, &QTabBar::currentChanged, m_pages, &QStackedWidget::setCurrentIndex);
}

int CommandBar::addTab(const QString& title) {
    m_pages->addWidget(new CommandRow(m_pages));
    return m_tabs->addTab(title);
}

void CommandBar::append(int tab, QWidget* widget) {
    const auto* page = static_cast<CommandRow*>(m_pages->widget(tab));
    page->row()->insertWidget(page->end(), widget);
}

void CommandBar::addSeparatorIfNeeded(int tab) {
    auto* page = static_cast<CommandRow*>(m_pages->widget(tab));
    if (page->end() == 0) {
        return;
    }
    auto* line = new QFrame(page);
    line->setFrameShape(QFrame::VLine);
    line->setObjectName(QStringLiteral("CommandBarSeparator"));
    append(tab, line);
}

void CommandBar::addGroup(int tab, const QStringList& commandIds) {
    QWidget* page = m_pages->widget(tab);
    if (!page) {
        return;
    }
    addSeparatorIfNeeded(tab);
    for (const QString& id : commandIds) {
        QAction* action = m_registry.action(id);
        if (!action) {
            continue;
        }
        QToolButton* b = makeButton(page);
        b->setDefaultAction(action);
        append(tab, b);
    }
}

void CommandBar::addFlyout(int tab, const QString& title, const QStringList& commandIds) {
    QWidget* page = m_pages->widget(tab);
    if (!page || commandIds.isEmpty()) {
        return;
    }
    QAction* primary = m_registry.action(commandIds.front());
    if (!primary) {
        return;
    }
    QToolButton* b = makeButton(page);
    b->setPopupMode(QToolButton::MenuButtonPopup);
    auto* menu = new QMenu(b);
    for (const QString& id : commandIds) {
        if (QAction* a = m_registry.action(id)) {
            menu->addAction(a);
        }
    }
    b->setMenu(menu);
    primary->setIconText(title); // what a button shows; menus have the whole name
    b->setDefaultAction(primary);
    // Keep the flyout usable (menu opens) even when the primary command is not implemented yet.
    b->setEnabled(true);
    append(tab, b);
}

void CommandBar::setCurrentTab(int index) { m_tabs->setCurrentIndex(index); }

void CommandBar::setTabVisible(int index, bool visible) {
    if (index < 0 || index >= m_tabs->count() || m_tabs->isTabVisible(index) == visible) {
        return;
    }
    m_tabs->setTabVisible(index, visible);
    if (!m_tabs->isTabVisible(m_tabs->currentIndex())) {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (m_tabs->isTabVisible(i)) {
                m_tabs->setCurrentIndex(i);
                break;
            }
        }
    }
}

void CommandBar::clearTabs() {
    while (m_tabs->count() > 0) {
        m_tabs->removeTab(0);
    }
    while (m_pages->count() > 0) {
        QWidget* w = m_pages->widget(0);
        m_pages->removeWidget(w);
        w->deleteLater();
    }
}

} // namespace bl::ui
