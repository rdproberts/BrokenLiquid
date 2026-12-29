#include "ui/CommandRegistry.h"

#include "ui/Icons.h"
#include "ui/KeyNames.h"

#include <spdlog/spdlog.h>

namespace bl::ui {

CommandRegistry::CommandRegistry(QWidget* owner) : QObject(owner), m_owner(owner) {}

QAction* CommandRegistry::add(const CommandSpec& spec, std::function<void()> handler) {
    if (m_actions.contains(spec.id)) {
        spdlog::warn("command '{}' registered twice", spec.id.toStdString());
        return m_actions.value(spec.id);
    }
    auto* action = new QAction(icon(spec.icon.isEmpty() ? spec.id : spec.icon, spec.label), spec.label, m_owner);
    action->setObjectName(spec.id);
    action->setMenuRole(QAction::NoRole); // a Mac's own menu takes what is meant for it (buildMenus), not what sounds like it
    action->setCheckable(spec.checkable);
    action->setShortcutContext(spec.scope == KeyScope::Graphics ? Qt::WidgetShortcut : Qt::WindowShortcut);
    if (!spec.plannedFor.isEmpty()) {
        action->setEnabled(false);
    }
    action->setStatusTip(keyNames(spec.tooltip.isEmpty() ? spec.label : spec.tooltip));

    const QString id = spec.id;
    connect(action, &QAction::triggered, this, [this, id, action, handler] {
        if (handler) {
            m_running = action;
            handler();
            m_running = nullptr;
        }
        noteRecent(id);
        emit commandTriggered(id);
    });

    m_actions.insert(spec.id, action);
    m_specs.insert(spec.id, spec);
    m_order << spec.id;
    applyShortcut(spec.id);
    if (spec.scope == KeyScope::Window) {
        m_owner->addAction(action); // makes the shortcut work anywhere in the window
    } else {
        for (const QPointer<QWidget>& graphics : m_graphics) {
            if (graphics) {
                graphics->addAction(action);
            }
        }
    }
    return action;
}

void CommandRegistry::applyShortcut(const QString& id) {
    QAction* action = m_actions.value(id);
    const CommandSpec& spec = m_specs[id];
    const auto custom = m_custom.constFind(id);
    const QKeySequence keys = custom != m_custom.constEnd() ? custom.value() : spec.shortcut;
    action->setShortcut(keys);
    QString tip = keyNames(spec.tooltip.isEmpty() ? spec.label : spec.tooltip);
    if (!keys.isEmpty()) {
        tip += QStringLiteral("  (%1)").arg(keys.toString(QKeySequence::NativeText));
    }
    if (!spec.plannedFor.isEmpty()) {
        tip += QStringLiteral("\nComing in %1.").arg(spec.plannedFor);
    }
    action->setToolTip(tip);
}

void CommandRegistry::setCustomShortcuts(const QHash<QString, QKeySequence>& shortcuts) {
    m_custom = shortcuts;
    for (const QString& id : m_order) {
        applyShortcut(id);
    }
}

void CommandRegistry::attachGraphics(QWidget* graphics) {
    m_graphics.removeAll(nullptr);
    m_graphics << graphics;
    for (const QString& id : m_order) {
        if (m_specs[id].scope == KeyScope::Graphics) {
            graphics->addAction(m_actions.value(id));
        }
    }
}

void CommandRegistry::remove(const QString& id) {
    if (QAction* a = m_actions.take(id)) {
        m_specs.remove(id);
        m_order.removeAll(id);
        m_recent.removeAll(id);
        a->deleteLater(); // it may be the one that runs
    }
}

QAction* CommandRegistry::action(const QString& id) const { return m_actions.value(id, nullptr); }

const CommandSpec* CommandRegistry::spec(const QString& id) const {
    auto it = m_specs.constFind(id);
    return it == m_specs.constEnd() ? nullptr : &it.value();
}

QList<QAction*> CommandRegistry::actions() const {
    QList<QAction*> list;
    list.reserve(m_order.size());
    for (const QString& id : m_order) {
        list << m_actions.value(id);
    }
    return list;
}

bool CommandRegistry::trigger(const QString& id) {
    QAction* a = action(id);
    if (!a || !a->isEnabled()) {
        return false;
    }
    a->trigger();
    return true;
}

void CommandRegistry::noteRecent(const QString& id) {
    // View commands are not interesting as "repeat last command" targets.
    if (id.startsWith(QLatin1String("view.")) || id == QLatin1String("command.repeat")) {
        return;
    }
    m_recent.removeAll(id);
    m_recent.prepend(id);
    while (m_recent.size() > 10) {
        m_recent.removeLast();
    }
}

} // namespace bl::ui
