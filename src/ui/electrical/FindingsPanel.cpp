#include "ui/electrical/FindingsPanel.h"

#include <QCheckBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {

constexpr int kPlace = Qt::UserRole;     // among the rows; -1: a group
constexpr int kGroup = Qt::UserRole + 1; // of a group
constexpr qsizetype kMostInGroup = 300;

QIcon dot(const QColor& colour) {
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(colour);
    p.drawEllipse(5, 5, 14, 14);
    return pixmap;
}

bool sameShown(const QList<FindingRow>& a, const QList<FindingRow>& b) {
    return std::ranges::equal(a, b, [](const FindingRow& x, const FindingRow& y) {
        return x.key == y.key && x.text == y.text && x.error == y.error && x.ignored == y.ignored;
    });
}

QString inFull(const FindingRow& f) {
    const QString why = f.ignored.isEmpty() ? QString() : QStringLiteral("\n") + FindingsPanel::tr("Ignored: %1").arg(f.ignored);
    return f.text + why + QStringLiteral("\n\n") + f.help;
}

} // namespace

FindingsPanel::FindingsPanel(const QString& name, QWidget* parent)
    : QWidget(parent), m_top(new QHBoxLayout), m_buttons(new QHBoxLayout), m_summary(new QLabel(this)), m_help(new QLabel(this)),
      m_list(new QTreeWidget(this)), m_all(new QCheckBox(tr("Show ignored"), this)), m_ignore(new QPushButton(tr("Ignore…"), this)) {
    setObjectName(name);
    setMinimumWidth(280);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 8);
    m_summary->setObjectName(QStringLiteral("PaneTitle"));
    m_summary->setWordWrap(true);
    auto* close = new QToolButton(this);
    close->setText(QStringLiteral("✕"));
    close->setAutoRaise(true);
    close->setToolTip(tr("Close the list"));
    m_top->addWidget(m_summary, 1);
    m_top->addWidget(close);
    layout->addLayout(m_top);
    m_list->setHeaderHidden(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setUniformRowHeights(false);
    m_list->setTextElideMode(Qt::ElideRight); // in full under the list, and in the tip
    m_list->header()->setStretchLastSection(true);
    layout->addWidget(m_list, 1);
    m_help->setWordWrap(true);
    m_help->setTextFormat(Qt::PlainText);
    m_help->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_help->setMinimumHeight(96); // or the list would jump from one to the next
    m_help->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(m_help);
    m_buttons->addWidget(m_ignore);
    m_buttons->addStretch(1);
    m_buttons->addWidget(m_all);
    layout->addLayout(m_buttons);

    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &FindingsPanel::showSelected);
    const auto go = [this](QTreeWidgetItem* item) {
        if (const int i = item ? item->data(0, kPlace).toInt() : -1; i >= 0 && i < m_rows.size()) {
            emit picked(i);
        }
    };
    connect(m_list, &QTreeWidget::itemClicked, this, go);
    connect(m_list, &QTreeWidget::itemActivated, this, go); // with the keys
    connect(m_all, &QCheckBox::toggled, this, &FindingsPanel::fill);
    connect(m_ignore, &QPushButton::clicked, this, &FindingsPanel::ignore);
    connect(close, &QToolButton::clicked, this, &FindingsPanel::closed);
}

void FindingsPanel::setIgnoring(bool on) {
    m_ignore->setVisible(on);
    m_all->setVisible(on);
}

QToolButton* FindingsPanel::addTool(const QString& text, const QString& tip) {
    auto* button = new QToolButton(this);
    button->setText(text);
    button->setToolTip(tip);
    m_top->insertWidget(m_top->count() - 1, button);
    return button;
}

QPushButton* FindingsPanel::addButton(const QString& text) {
    auto* button = new QPushButton(text, this);
    m_buttons->insertWidget(m_buttons->count() - 2, button);
    return button;
}

bool FindingsPanel::showsIgnored() const { return m_all->isChecked(); }
void FindingsPanel::showIgnored(bool on) { m_all->setChecked(on); }

void FindingsPanel::list(QList<FindingRow> rows, const QString& summary) {
    const auto ignored = std::ranges::count_if(rows, [](const FindingRow& f) { return !f.ignored.isEmpty(); });
    m_summary->setText(ignored ? tr("%1 (%2 ignored)").arg(summary).arg(ignored) : summary);
    if (!rows.isEmpty() && sameShown(rows, m_rows)) {
        m_rows = std::move(rows);
        return;
    }
    // By their keys, as their places may be others now.
    QSet<QString> chosen;
    for (const int i : selected()) {
        chosen.insert(m_rows.at(i).key);
    }
    const QTreeWidgetItem* first = m_list->itemAt(2, 2);
    const int was = first ? first->data(0, kPlace).toInt() : -1;
    const QString above = was >= 0 && was < m_rows.size() ? m_rows.at(was).key : QString();
    m_rows = std::move(rows);
    fill();
    QTreeWidgetItem* top = nullptr;
    {
        const QSignalBlocker quiet(m_list);
        for (QTreeWidgetItemIterator it(m_list); *it; ++it) {
            if (const int i = (*it)->data(0, kPlace).toInt(); i >= 0) {
                (*it)->setSelected(chosen.contains(m_rows.at(i).key));
                top = !above.isEmpty() && m_rows.at(i).key == above ? *it : top;
            }
        }
    }
    if (top) {
        m_list->scrollToItem(top, QAbstractItemView::PositionAtTop);
    }
    showSelected();
}

void FindingsPanel::fill() {
    QSet<int> shut;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        if (const QTreeWidgetItem* group = m_list->topLevelItem(i); !group->isExpanded()) {
            shut.insert(group->data(0, kGroup).toInt());
        }
    }
    {
        const QSignalBlocker quiet(m_list);
        m_list->setUpdatesEnabled(false);
        m_list->clear();
        const QIcon error = dot(QColor(214, 58, 42)), warning = dot(QColor(214, 138, 0)), off = dot(QColor(150, 158, 166));
        const auto isShown = [this](const FindingRow& f) { return f.ignored.isEmpty() || m_all->isChecked(); };
        QHash<int, int> counts;
        for (const FindingRow& f : std::as_const(m_rows)) {
            counts[f.group] += isShown(f);
        }
        QTreeWidgetItem* group = nullptr;
        qsizetype count = 0;
        for (qsizetype i = 0; i < m_rows.size(); ++i) {
            const FindingRow& f = m_rows.at(i);
            if (!isShown(f)) {
                continue;
            }
            if (!group || group->data(0, kGroup).toInt() != f.group) {
                group = new QTreeWidgetItem(m_list, {tr("%1 (%2)").arg(f.groupTitle).arg(counts.value(f.group))});
                group->setData(0, kPlace, -1);
                group->setData(0, kGroup, f.group);
                QFont bold = m_list->font();
                bold.setBold(true);
                group->setFont(0, bold);
                group->setExpanded(!shut.contains(f.group));
                count = 0;
            }
            if (++count > kMostInGroup) {
                if (count == kMostInGroup + 1) {
                    auto* more = new QTreeWidgetItem(group, {tr("and more. Put these right first.")});
                    more->setData(0, kPlace, -1);
                }
                continue;
            }
            auto* item = new QTreeWidgetItem(group, {f.ignored.isEmpty() ? f.text : tr("%1 Ignored: %2").arg(f.text, f.ignored)});
            item->setIcon(0, !f.ignored.isEmpty() ? off : f.error ? error : warning);
            item->setToolTip(0, inFull(f));
            item->setData(0, kPlace, static_cast<int>(i));
        }
        m_list->setUpdatesEnabled(true);
    }
    showSelected();
}

QList<int> FindingsPanel::selected() const {
    QList<int> out;
    for (const QTreeWidgetItem* item : m_list->selectedItems()) {
        if (const int i = item->data(0, kPlace).toInt(); i >= 0 && i < m_rows.size()) {
            out << i;
        }
    }
    return out;
}

bool FindingsPanel::choose(int group) {
    for (QTreeWidgetItemIterator it(m_list); *it; ++it) {
        if (const int i = (*it)->data(0, kPlace).toInt(); i >= 0 && m_rows.at(i).group == group) {
            m_list->setCurrentItem(*it);
            emit picked(i);
            return true;
        }
    }
    return false;
}

void FindingsPanel::showSelected() {
    const QList<int> chosen = selected();
    m_help->setText(chosen.isEmpty() ? m_rows.isEmpty() ? m_nothing : tr("Click one to go there.")
                    : chosen.size() == 1 ? inFull(m_rows.at(chosen.front())) : tr("%1 selected").arg(chosen.size()));
    const bool back = !chosen.isEmpty() && std::ranges::none_of(chosen, [this](int i) { return m_rows.at(i).ignored.isEmpty(); });
    m_ignore->setText(back ? tr("Count Again") : tr("Ignore…"));
    m_ignore->setEnabled(!chosen.isEmpty());
    emit chosenChanged();
}

void FindingsPanel::ignore() {
    const QList<int> chosen = selected();
    if (chosen.isEmpty()) {
        return;
    }
    QStringList keys;
    for (const int i : chosen) {
        keys << m_rows.at(i).key;
    }
    QString reason;
    if (std::ranges::any_of(chosen, [this](int i) { return m_rows.at(i).ignored.isEmpty(); })) {
        const QString question = chosen.size() == 1 ? tr("Why is this right as it is?\n\n%1").arg(m_rows.at(chosen.front()).text)
                                                    : tr("Why are these %1 right as they are?").arg(chosen.size());
        bool ok = false;
        do {
            reason = QInputDialog::getText(this, tr("Ignore"), question, QLineEdit::Normal, reason, &ok).trimmed();
            if (!ok) {
                return;
            }
        } while (reason.isEmpty());
    }
    emit ignoreAsked(keys, reason);
}

} // namespace bl::ui
