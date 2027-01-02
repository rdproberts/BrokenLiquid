#include "ui/board/CircuitPanel.h"

#include "board/BoardDocument.h"

#include <QCheckBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {

constexpr int kPlace = Qt::UserRole;      // in the list shown; -1: a group
constexpr int kFault = Qt::UserRole + 1;  // of a group
constexpr qsizetype kMostInGroup = 300;

const QColor kError(214, 58, 42), kWarning(214, 138, 0);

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

bool sameShown(const QList<board::CircuitFinding>& a, const QList<board::CircuitFinding>& b) {
    return std::ranges::equal(a, b, [](const board::CircuitFinding& x, const board::CircuitFinding& y) {
        return x.key == y.key && x.text == y.text && x.weight == y.weight && x.ignored == y.ignored;
    });
}

QString inFull(const board::CircuitFinding& f) {
    const QString why = f.ignored.isEmpty() ? QString() : QStringLiteral("\n") + CircuitPanel::tr("Ignored: %1").arg(f.ignored);
    return f.text + why + QStringLiteral("\n\n") + f.help;
}

} // namespace

CircuitPanel::CircuitPanel(board::BoardDocument* document, QWidget* parent)
    : QWidget(parent), m_document(document), m_summary(new QLabel(this)), m_help(new QLabel(this)), m_list(new QTreeWidget(this)),
      m_all(new QCheckBox(tr("Show ignored"), this)), m_ignore(new QPushButton(tr("Ignore…"), this)),
      m_mark(new QPushButton(tr("Mark as Not Connected"), this)), m_wait(new QTimer(this)) {
    setObjectName(QStringLiteral("CircuitPanel"));
    setMinimumWidth(280);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 8);
    auto* top = new QHBoxLayout;
    m_summary->setObjectName(QStringLiteral("PaneTitle"));
    auto* rules = new QToolButton(this);
    rules->setText(tr("Rules…"));
    rules->setToolTip(tr("Choose what is looked for, and which pins may meet"));
    auto* close = new QToolButton(this);
    close->setText(QStringLiteral("✕"));
    close->setAutoRaise(true);
    close->setToolTip(tr("Close the list"));
    top->addWidget(m_summary, 1);
    top->addWidget(rules);
    top->addWidget(close);
    layout->addLayout(top);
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
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(m_ignore);
    buttons->addWidget(m_mark);
    buttons->addStretch(1);
    buttons->addWidget(m_all);
    layout->addLayout(buttons);

    m_wait->setSingleShot(true);
    m_wait->setInterval(0);
    connect(m_wait, &QTimer::timeout, this, &CircuitPanel::refresh);
    connect(document, &doc::DocumentBase::modelChanged, this, [this] {
        if (isVisible()) {
            m_wait->start();
        }
    });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &CircuitPanel::showSelected);
    const auto go = [this](QTreeWidgetItem* item) {
        const int i = item ? item->data(0, kPlace).toInt() : -1;
        if (i >= 0 && i < m_shown.size() && !m_shown.at(i).page.isNull()) {
            emit picked(m_shown.at(i).page, m_shown.at(i).item);
        }
    };
    connect(m_list, &QTreeWidget::itemClicked, this, go);
    connect(m_list, &QTreeWidget::itemActivated, this, go); // with the keys
    connect(m_all, &QCheckBox::toggled, this, [this] {
        m_shown.clear();
        refresh();
    });
    connect(m_ignore, &QPushButton::clicked, this, &CircuitPanel::ignore);
    connect(m_mark, &QPushButton::clicked, this, &CircuitPanel::mark);
    connect(rules, &QToolButton::clicked, this, &CircuitPanel::editRules);
    connect(close, &QToolButton::clicked, this, &CircuitPanel::closed);
}

void CircuitPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    m_wait->start();
}

void CircuitPanel::refresh() {
    m_wait->stop();
    if (!m_document) {
        return;
    }
    const QList<board::CircuitFinding>& all = m_document->circuitFindings();
    QList<board::CircuitFinding> now;
    qsizetype ignored = 0;
    for (const board::CircuitFinding& f : all) {
        ignored += !f.ignored.isEmpty();
        if (f.ignored.isEmpty() || m_all->isChecked()) {
            now.append(f);
        }
    }
    m_summary->setText(ignored ? tr("%1 (%2 ignored)").arg(board::summaryOf(all)).arg(ignored) : board::summaryOf(all));
    if (sameShown(now, m_shown) && m_list->topLevelItemCount() > 0) {
        m_shown = std::move(now); // ids of pages and things may be others
        return;
    }
    // What was open, selected and in view stays so.
    QSet<int> shut;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        if (const QTreeWidgetItem* group = m_list->topLevelItem(i); !group->isExpanded()) {
            shut.insert(group->data(0, kFault).toInt());
        }
    }
    QSet<QString> chosen;
    for (const board::CircuitFinding& f : selected()) {
        chosen.insert(f.key);
    }
    const QTreeWidgetItem* first = m_list->itemAt(2, 2);
    const int was = first ? first->data(0, kPlace).toInt() : -1;
    const QString above = was >= 0 && was < m_shown.size() ? m_shown.at(was).key : QString();
    m_shown = std::move(now);
    {
        const QSignalBlocker quiet(m_list);
        m_list->setUpdatesEnabled(false);
        m_list->clear();
        const QIcon error = dot(kError), warning = dot(kWarning), off = dot(QColor(150, 158, 166));
        QTreeWidgetItem* group = nullptr;
        QTreeWidgetItem* top = nullptr;
        qsizetype count = 0;
        for (qsizetype i = 0; i < m_shown.size(); ++i) {
            const board::CircuitFinding& f = m_shown.at(i);
            if (!group || group->data(0, kFault).toInt() != int(f.fault)) {
                count = std::ranges::count(m_shown, f.fault, &board::CircuitFinding::fault);
                group = new QTreeWidgetItem(m_list, {tr("%1 (%2)").arg(board::titleOf(f.fault)).arg(count)});
                group->setData(0, kPlace, -1);
                group->setData(0, kFault, int(f.fault));
                QFont bold = m_list->font();
                bold.setBold(true);
                group->setFont(0, bold);
                group->setExpanded(!shut.contains(int(f.fault)));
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
            item->setIcon(0, !f.ignored.isEmpty() ? off : f.weight == board::FindingWeight::Error ? error : warning);
            item->setToolTip(0, inFull(f));
            item->setData(0, kPlace, int(i));
            item->setSelected(chosen.contains(f.key));
            if (!above.isEmpty() && f.key == above) {
                top = item;
            }
        }
        if (top) {
            m_list->scrollToItem(top, QAbstractItemView::PositionAtTop);
        }
        m_list->setUpdatesEnabled(true);
    }
    showSelected();
}

QList<board::CircuitFinding> CircuitPanel::selected() const {
    QList<board::CircuitFinding> out;
    for (const QTreeWidgetItem* item : m_list->selectedItems()) {
        if (const int i = item->data(0, kPlace).toInt(); i >= 0 && i < m_shown.size()) {
            out.append(m_shown.at(i));
        }
    }
    return out;
}

void CircuitPanel::select(board::CircuitFault fault) {
    refresh();
    for (QTreeWidgetItemIterator it(m_list); *it; ++it) {
        const int i = (*it)->data(0, kPlace).toInt();
        if (i >= 0 && m_shown.at(i).fault == fault) {
            m_list->setCurrentItem(*it);
            emit m_list->itemClicked(*it, 0);
            return;
        }
    }
}

void CircuitPanel::showSelected() {
    const auto chosen = selected();
    m_help->setText(chosen.isEmpty() ? m_shown.isEmpty() ? tr("The circuit has none of the faults that are looked for.") : tr("Click one to go there.")
                    : chosen.size() == 1 ? inFull(chosen.front()) : tr("%1 selected").arg(chosen.size()));
    const bool back = !chosen.isEmpty() && std::ranges::none_of(chosen, [](const auto& f) { return f.ignored.isEmpty(); });
    m_ignore->setText(back ? tr("Count Again") : tr("Ignore…"));
    m_ignore->setEnabled(!chosen.isEmpty());
    m_mark->setVisible(std::ranges::any_of(chosen, [](const board::CircuitFinding& f) {
        return f.net.isNull() && (f.fault == board::CircuitFault::PinOpen || f.fault == board::CircuitFault::InputOpen);
    }));
}

void CircuitPanel::ignore() {
    const auto chosen = selected();
    if (chosen.isEmpty() || !m_document) {
        return;
    }
    const bool back = std::ranges::none_of(chosen, [](const auto& f) { return f.ignored.isEmpty(); });
    QString reason;
    if (!back) {
        bool ok = false;
        do {
            reason = QInputDialog::getText(this, tr("Ignore"), chosen.size() == 1 ? tr("Why is this right as it is?\n\n%1").arg(chosen.front().text)
                                                                                  : tr("Why are these %1 right as they are?").arg(chosen.size()),
                                           QLineEdit::Normal, reason, &ok).trimmed();
            if (!ok) {
                return;
            }
        } while (reason.isEmpty());
    }
    m_document->transact(back ? tr("Count Again") : tr("Ignore"), [&](board::Design& design) {
        bool any = false;
        for (const board::CircuitFinding& f : chosen) {
            any |= board::ignoreFinding(design, f.key, reason);
        }
        return any;
    });
}

void CircuitPanel::mark() {
    const auto chosen = selected();
    if (m_document) {
        m_document->transact(tr("Not Connected"), [&](board::Design& design) {
            bool any = false;
            for (const board::CircuitFinding& f : chosen) {
                any |= board::markOpen(design, f);
            }
            return any;
        });
    }
}

void CircuitPanel::editRules() {
    if (!m_document) {
        return;
    }
    board::CircuitRules rules = m_document->design().circuitRules;
    if (editCircuitRules(this, rules)) {
        m_document->transact(tr("Rules of the Check"), [&](board::Design& design) {
            design.circuitRules = rules;
            return true;
        });
    }
}

} // namespace bl::ui
