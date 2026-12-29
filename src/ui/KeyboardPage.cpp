#include "ui/KeyboardPage.h"

#include "ui/CommandRegistry.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

enum Column { Name, Keys };
constexpr int kId = Qt::UserRole;

// What a running command and text fields need for themselves.
bool isReserved(const QKeySequence& keys) {
    for (const int key : {Qt::Key_Escape, Qt::Key_Delete, Qt::Key_Enter, Qt::Key_D, Qt::Key_Tab, Qt::Key_Backspace}) {
        if (keys == QKeySequence(key)) {
            return true;
        }
    }
    return keys == QKeySequence(Qt::CTRL | Qt::Key_K) || keys == QKeySequence(Qt::CTRL | Qt::Key_C) ||
           keys == QKeySequence(Qt::CTRL | Qt::Key_V) || keys == QKeySequence(Qt::CTRL | Qt::Key_X) ||
           keys == QKeySequence(Qt::CTRL | Qt::Key_A);
}

} // namespace

KeyboardPage::KeyboardPage(CommandRegistry& registry, QWidget* parent)
    : QWidget(parent), m_registry(registry), m_filter(new QLineEdit(this)), m_list(new QTreeWidget(this)),
      m_edit(new QKeySequenceEdit(this)), m_clear(new QPushButton(tr("Remove"), this)),
      m_reset(new QPushButton(tr("Default"), this)), m_note(new QLabel(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_filter->setPlaceholderText(tr("Find a command or a key"));
    m_filter->setClearButtonEnabled(true);
    layout->addWidget(m_filter);

    m_list->setColumnCount(2);
    m_list->setHeaderLabels({tr("Command"), tr("Keys")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(Name, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(Keys, QHeaderView::ResizeToContents);
    for (const QString& id : registry.ids()) {
        const CommandSpec* spec = registry.spec(id);
        if (!spec->plannedFor.isEmpty()) {
            continue;
        }
        const QAction* action = registry.action(id);
        if (!action->isVisible()) {
            continue; // a preview that is not turned on
        }
        auto* item = new QTreeWidgetItem(m_list);
        item->setText(Name, spec->label);
        item->setIcon(Name, action->icon());
        item->setData(Name, kId, id);
        item->setToolTip(Name, spec->tooltip);
        setKeys(item, action->shortcut());
        m_items.insert(id, item);
    }
    m_list->sortItems(Name, Qt::AscendingOrder);
    layout->addWidget(m_list, 1);

    auto* row = new QHBoxLayout();
    auto* label = new QLabel(tr("Press the new keys:"), this);
    label->setBuddy(m_edit);
    m_edit->setMaximumSequenceLength(1);
    m_edit->setClearButtonEnabled(true);
    row->addWidget(label);
    row->addWidget(m_edit, 1);
    row->addWidget(m_clear);
    row->addWidget(m_reset);
    layout->addLayout(row);
    m_note->setWordWrap(true);
    m_note->setObjectName(QStringLiteral("PaneHint"));
    layout->addWidget(m_note);

    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (QTreeWidgetItem* item : std::as_const(m_items)) {
            item->setHidden(!item->text(Name).contains(text, Qt::CaseInsensitive) &&
                            !item->text(Keys).contains(text, Qt::CaseInsensitive));
        }
    });
    connect(m_list, &QTreeWidget::currentItemChanged, this, &KeyboardPage::showCurrent);
    connect(m_edit, &QKeySequenceEdit::editingFinished, this, [this] {
        if (!m_edit->keySequence().isEmpty()) {
            assign(m_edit->keySequence());
        }
    });
    connect(m_clear, &QPushButton::clicked, this, [this] { assign({}); });
    connect(m_reset, &QPushButton::clicked, this, [this] {
        if (const QTreeWidgetItem* item = m_list->currentItem()) {
            assign(m_registry.spec(item->data(Name, kId).toString())->shortcut);
        }
    });
    showCurrent();
}

void KeyboardPage::setKeys(QTreeWidgetItem* item, const QKeySequence& keys) {
    item->setData(Keys, kId, QVariant::fromValue(keys));
    item->setText(Keys, keys.toString(QKeySequence::NativeText));
}

QTreeWidgetItem* KeyboardPage::holderOf(const QKeySequence& keys, const QTreeWidgetItem* except) const {
    for (QTreeWidgetItem* item : m_items) {
        if (item != except && !keys.isEmpty() && item->data(Keys, kId).value<QKeySequence>() == keys) {
            return item;
        }
    }
    return nullptr;
}

void KeyboardPage::showCurrent() {
    const QTreeWidgetItem* item = m_list->currentItem();
    for (QWidget* w : {static_cast<QWidget*>(m_edit), static_cast<QWidget*>(m_clear), static_cast<QWidget*>(m_reset)}) {
        w->setEnabled(item != nullptr);
    }
    const QSignalBlocker quiet(m_edit);
    m_edit->setKeySequence(item ? item->data(Keys, kId).value<QKeySequence>() : QKeySequence());
    m_note->setText(item ? item->toolTip(Name) : tr("Pick a command to change its keys."));
}

void KeyboardPage::assign(const QKeySequence& keys) {
    QTreeWidgetItem* item = m_list->currentItem();
    if (!item) {
        return;
    }
    if (isReserved(keys) && keys != m_registry.spec(item->data(Name, kId).toString())->shortcut) {
        showCurrent();
        m_note->setText(tr("%1 is used by text fields or the command that is running.").arg(keys.toString(QKeySequence::NativeText)));
        return;
    }
    QTreeWidgetItem* had = holderOf(keys, item);
    if (had) {
        setKeys(had, {});
    }
    setKeys(item, keys);
    showCurrent();
    if (had) {
        m_note->setText(tr("%1 was %2 before, which has no keys now.").arg(keys.toString(QKeySequence::NativeText), had->text(Name)));
    }
}

void KeyboardPage::resetAll() {
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        setKeys(it.value(), m_registry.spec(it.key())->shortcut);
    }
    showCurrent();
}

void KeyboardPage::apply() {
    QHash<QString, QKeySequence> changed = m_registry.customShortcuts(); // keeps those of plugins not here now
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        const auto keys = it.value()->data(Keys, kId).value<QKeySequence>();
        if (keys == m_registry.spec(it.key())->shortcut) {
            changed.remove(it.key());
        } else {
            changed.insert(it.key(), keys);
        }
    }
    m_registry.setCustomShortcuts(changed);
}

} // namespace bl::ui
