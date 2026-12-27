#include "ui/CommandBar.h"

#include "ui/CommandBarLayout.h"
#include "ui/CommandRegistry.h"
#include "ui/Icons.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {
constexpr int kIconSize = 30;

// The label uses the full width, even on a split button. Only the icon shares its row with
// the arrow. Qt still handles the two actions, keyboard navigation and the menu itself.
class CommandButton : public QToolButton {
public:
    using QToolButton::QToolButton;

    QSize sizeHint() const override {
        const int label = fontMetrics().size(Qt::TextShowMnemonic, text()).width();
        const int minimum = popupMode() == MenuButtonPopup ? 64 : 54;
        return {std::max(minimum, label + 14), kIconSize + fontMetrics().height() + 14};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Down && !(event->modifiers() & ~Qt::KeypadModifier) && menu()) {
            showMenu();
            return;
        }
        QToolButton::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        QStylePainter painter(this);
        QRect arrow;
        if (popupMode() == MenuButtonPopup) {
            arrow = style()->subControlRect(QStyle::CC_ToolButton, &option, QStyle::SC_ToolButtonMenu, this);
        }

        // Use the same frame for every button, including the menu and its hover highlight.
        option.features = QStyleOptionToolButton::None;
        option.subControls = QStyle::SC_ToolButton;
        option.icon = {};
        option.text.clear();
        painter.drawComplexControl(QStyle::CC_ToolButton, option);

        const int y = 5 + kIconSize / 2;
        QRect image(0, 5, width(), kIconSize);
        if (!arrow.isEmpty()) {
            image.setWidth(width() - arrow.width() + 6);
            image = QStyle::visualRect(layoutDirection(), rect(), image);
            painter.setRenderHint(QPainter::Antialiasing);
            if (option.activeSubControls.testFlag(QStyle::SC_ToolButtonMenu) && underMouse()) {
                QColor tint = palette().highlight().color();
                tint.setAlpha(45);
                painter.fillRect(arrow.adjusted(1, 2, -2, -1), tint);
            }
            if (underMouse() || hasFocus() || isDown()) {
                const int line = isRightToLeft() ? arrow.right() : arrow.left();
                painter.setPen(palette().color(QPalette::Mid));
                painter.drawLine(line, y - 12, line, y + 12);
            }
            const int x = arrow.center().x();
            painter.setPen(QPen(palette().buttonText(), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QPoint points[]{{x - 4, y - 2}, {x, y + 2}, {x + 4, y - 2}};
            painter.drawPolyline(points, 3);
        }
        const QRect bounds = QStyle::alignedRect(layoutDirection(), Qt::AlignCenter, iconSize(), image);
        icon().paint(&painter, bounds, Qt::AlignCenter,
                     isEnabled() ? QIcon::Normal : QIcon::Disabled, isChecked() ? QIcon::On : QIcon::Off);
        const QRect label(0, kIconSize + 8, width(), fontMetrics().height());
        painter.drawItemText(label, Qt::AlignCenter | Qt::TextShowMnemonic | Qt::TextHideMnemonic,
                             palette(), isEnabled(), text(), QPalette::ButtonText);
    }
};

QToolButton* makeButton(QWidget* parent) {
    auto* b = new CommandButton(parent);
    b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    b->setIconSize(QSize(kIconSize, kIconSize));
    b->setAutoRaise(true);
    // Not by a click: after a command was clicked, Space and the like still belong to the 3D view.
    b->setFocusPolicy(Qt::TabFocus);
    b->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    b->setObjectName(QStringLiteral("CommandButton"));
    return b;
}

// The commands of a tab, side by side. Those that do not fit are in the menu of a button at the end.
class CommandRow : public QWidget {
public:
    explicit CommandRow(QWidget* parent) : QWidget(parent), m_more(makeButton(this)) {
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(6, 4, 6, 2);
        row->setSpacing(2);
        row->addStretch(1);
        row->addWidget(m_more);
        m_more->setObjectName(QStringLiteral("CommandBarMore"));
        m_more->setText(CommandBar::tr("More"));
        m_more->setIcon(icon(QStringLiteral("more")));
        m_more->setToolTip(CommandBar::tr("More commands"));
        m_more->setAccessibleName(CommandBar::tr("More commands"));
        m_more->setPopupMode(QToolButton::InstantPopup);
        m_more->setMenu(new QMenu(m_more));
        m_more->hide();
        connect(m_more->menu(), &QMenu::aboutToShow, this, [this] { fillMenu(); });
    }

    QHBoxLayout* row() const { return static_cast<QHBoxLayout*>(layout()); }
    // Insert commands before the stretch and More.
    int end() const { return row()->count() - 2; }

    void append(QWidget* widget) {
        if (auto* button = qobject_cast<QToolButton*>(widget)) {
            button->setAccessibleName(button->text());
            QWidget::setTabOrder(button, m_more);
        }
        row()->insertWidget(end(), widget);
    }

    QSize minimumSizeHint() const override { return {120, QWidget::minimumSizeHint().height()}; }

    void prefer(const QStringList& ids) {
        m_preferred = ids;
        fit();
    }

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
        std::vector<CommandItem> items;
        for (int i = 0; i < end(); ++i) {
            const auto* button = qobject_cast<QToolButton*>(item(i));
            const auto* action = button ? button->defaultAction() : nullptr;
            items.push_back({item(i)->sizeHint().width(), !button,
                             action && m_preferred.contains(action->objectName())});
        }
        const auto layout = fitCommands(items, room, row()->spacing(), m_more->sizeHint().width());
        m_fitting = true;
        for (int i = 0; i < end(); ++i) {
            item(i)->setVisible(layout.visible[i]);
        }
        m_more->setVisible(layout.more);
        m_fitting = false;
    }

    void fillMenu() {
        QMenu* menu = m_more->menu();
        menu->clear();
        for (int i = 0; i < end(); ++i) {
            QWidget* widget = item(i);
            const auto* button = qobject_cast<QToolButton*>(widget);
            if (!button) {
                menu->addSeparator();
            } else if (!widget->isHidden()) {
                continue;
            } else if (QMenu* others = button->menu()) {
                QAction* sub = menu->addMenu(others);
                sub->setText(button->text());
                sub->setIcon(button->icon());
            } else {
                menu->addAction(button->defaultAction());
            }
        }
    }

    QStringList m_preferred;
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

void CommandBar::addSeparatorIfNeeded(int tab) {
    auto* page = static_cast<CommandRow*>(m_pages->widget(tab));
    if (page->end() == 0) {
        return;
    }
    auto* line = new QFrame(page);
    line->setFrameShape(QFrame::VLine);
    line->setObjectName(QStringLiteral("CommandBarSeparator"));
    page->append(line);
}

void CommandBar::addGroup(int tab, const QStringList& commandIds) {
    auto* page = static_cast<CommandRow*>(m_pages->widget(tab));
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
        page->append(b);
    }
}

void CommandBar::addFlyout(int tab, const QString& title, const QStringList& commandIds) {
    auto* page = static_cast<CommandRow*>(m_pages->widget(tab));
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
    page->append(b);
}

void CommandBar::prefer(int tab, const QStringList& ids) {
    static_cast<CommandRow*>(m_pages->widget(tab))->prefer(ids);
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
