#include "ui/board/NumberingDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTableWidget>

#include <algorithm>

namespace bl::ui {
namespace {

enum Column { Lock, Now, New, Value, OnPage, Columns };

QTableWidgetItem* cell(const QString& text) {
    auto* item = new QTableWidgetItem(text);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    return item;
}

} // namespace

NumberingDialog::NumberingDialog(board::BoardDocument& document, std::function<void(const QList<QUuid>&)> show, QWidget* parent)
    : QDialog(parent), m_document(document), m_show(std::move(show)), m_draft(document.design()), m_new(new QRadioButton(tr("Only new components"))),
      m_all(new QRadioButton(tr("All components"))), m_order(new QComboBox), m_first(new QSpinBox), m_byPage(new QCheckBox(tr("Each page starts with its own number"))),
      m_pages(new QTableWidget(0, 2)), m_table(new QTableWidget(0, Columns)), m_status(new QLabel) {
    setWindowTitle(tr("Number Components"));
    setObjectName(QStringLiteral("NumberingDialog"));
    const board::NumberingRule& rule = m_draft.circuit.numbering;
    m_new->setToolTip(tr("Those placed since they were numbered last, those without a number, and those whose reference another one has too"));
    m_all->setToolTip(tr("All but the locked ones, and those with a name of their own, such as MAINS"));
    m_new->setChecked(true);
    m_order->addItems({tr("Row by row, from the top"), tr("Column by column, from the left")});
    m_order->setCurrentIndex(rule.down ? 1 : 0);
    m_first->setRange(0, board::kLastStart);
    m_first->setValue(rule.first);
    m_byPage->setChecked(rule.byPage);

    m_pages->setHorizontalHeaderLabels({tr("Page"), tr("First number")});
    m_pages->verticalHeader()->hide();
    m_pages->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_pages->setRowCount(static_cast<int>(m_draft.circuit.pages.size()));
    m_pages->setMaximumHeight(150);
    for (int i = 0; i < m_pages->rowCount(); ++i) {
        const board::Page& page = m_draft.circuit.pages.at(i);
        m_pages->setItem(i, 0, cell(page.name));
        auto* start = new QSpinBox;
        start->setRange(0, board::kLastStart);
        start->setFrame(false);
        board::Circuit byPage = m_draft.circuit;
        byPage.numbering.byPage = true;
        start->setValue(board::startOf(byPage, page.id));
        m_pages->setCellWidget(i, 1, start);
        connect(start, &QSpinBox::valueChanged, this, [this, id = page.id](int number) {
            m_draft.circuit.numbering.pages.insert(id, number);
            work();
        });
    }

    m_table->setHorizontalHeaderLabels({tr("Lock"), tr("Now"), tr("New"), tr("Value"), tr("Page")});
    m_table->horizontalHeaderItem(Lock)->setToolTip(tr("Locked components keep their reference"));
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(24);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setAlternatingRowColors(true);
    m_table->setColumnWidth(Lock, 46);
    m_table->setColumnWidth(Now, 90);
    m_table->setColumnWidth(New, 90);
    m_table->setColumnWidth(Value, 130);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);

    auto* layout = new QHBoxLayout;
    auto* left = new QVBoxLayout;
    auto* form = new QFormLayout;
    left->addWidget(m_new);
    left->addWidget(m_all);
    left->addSpacing(8);
    form->addRow(tr("Order"), m_order);
    form->addRow(tr("First number"), m_first);
    left->addLayout(form);
    left->addWidget(m_byPage);
    left->addWidget(m_pages);
    left->addStretch(1);
    layout->addLayout(left);
    layout->addWidget(m_table, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Number"));
    auto* all = new QVBoxLayout(this);
    all->addLayout(layout, 1);
    all->addWidget(m_status);
    all->addWidget(buttons);
    resize(840, 480);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_all, &QRadioButton::toggled, this, &NumberingDialog::work);
    connect(m_order, &QComboBox::currentIndexChanged, this, &NumberingDialog::work);
    connect(m_first, &QSpinBox::valueChanged, this, &NumberingDialog::work);
    connect(m_byPage, &QCheckBox::toggled, this, &NumberingDialog::work);
    connect(m_table, &QTableWidget::itemChanged, this, [this](const QTableWidgetItem* item) {
        if (item->column() != Lock || item->row() >= static_cast<int>(m_parts.size())) {
            return;
        }
        const QUuid id = m_parts[static_cast<std::size_t>(item->row())].component;
        const auto& list = std::as_const(m_draft.circuit).components;
        const auto it = std::ranges::find(list, id, &board::Component::id);
        if (const bool locked = item->checkState() == Qt::Checked; it != list.end() && it->locked != locked) {
            m_draft.circuit.components[it - list.begin()].locked = locked;
            QMetaObject::invokeMethod(this, &NumberingDialog::work, Qt::QueuedConnection); // the table is still at it
        }
    });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] {
        QList<QUuid> chosen;
        for (const QModelIndex& row : m_table->selectionModel()->selectedRows()) {
            chosen << m_parts[static_cast<std::size_t>(row.row())].component;
        }
        if (m_show && !chosen.isEmpty()) {
            m_show(chosen);
        }
    });
    connect(&document, &doc::DocumentBase::modelChanged, this, [this] {
        if (!m_document.previewing() && isVisible()) {
            reject(); // changed by a script or an assistant
        }
    });
    work();
}

NumberingDialog::~NumberingDialog() { m_document.cancelPreview(); }

void NumberingDialog::setAll(bool all) { (all ? m_all : m_new)->setChecked(true); }

void NumberingDialog::work() {
    board::NumberingRule& rule = m_draft.circuit.numbering;
    rule.down = m_order->currentIndex() == 1;
    rule.first = m_first->value();
    rule.byPage = m_byPage->isChecked();
    m_first->setEnabled(!rule.byPage);
    m_pages->setVisible(rule.byPage);
    m_parts = board::renumbered(m_draft, m_all->isChecked() ? board::Renumber::All : board::Renumber::New);
    fill();
    m_document.preview([this](board::Design& d) {
        d = m_draft;
        board::renumber(d.circuit, m_parts);
    });
}

void NumberingDialog::fill() {
    const QSignalBlocker quiet(m_table);
    const QList<QTableWidgetItem*> chosen = m_table->selectedItems();
    const int current = chosen.isEmpty() ? -1 : chosen.front()->row();
    m_table->setRowCount(static_cast<int>(m_parts.size()));
    QHash<QUuid, const board::Component*> components;
    for (const board::Component& c : std::as_const(m_draft.circuit).components) {
        components.insert(c.id, &c);
    }
    QHash<QString, int> before, after;
    for (const board::Renumbered& part : m_parts) {
        ++before[part.before.toCaseFolded()];
        ++after[part.after.toCaseFolded()];
    }
    int changed = 0, kept = 0;
    const QColor red(214, 58, 42);
    for (int r = 0; r < m_table->rowCount(); ++r) {
        const board::Renumbered& part = m_parts[static_cast<std::size_t>(r)];
        const board::Component& c = *components.value(part.component);
        auto* lock = new QTableWidgetItem;
        lock->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        lock->setCheckState(c.locked ? Qt::Checked : Qt::Unchecked);
        m_table->setItem(r, Lock, lock);
        auto* now = cell(part.before);
        if (before.value(part.before.toCaseFolded()) > 1) {
            now->setForeground(red);
            now->setToolTip(tr("Components called so: %1").arg(before.value(part.before.toCaseFolded())));
        }
        m_table->setItem(r, Now, now);
        auto* next = cell(part.after);
        if (part.changes()) {
            QFont bold = next->font();
            bold.setBold(true);
            next->setFont(bold);
        } else {
            next->setForeground(QColor(140, 140, 140));
        }
        if (after.value(part.after.toCaseFolded()) > 1) { // two locked ones, or names of somebody's own
            next->setForeground(red);
            next->setToolTip(tr("Several components keep this reference. Unlock or rename one of them."));
        }
        m_table->setItem(r, New, next);
        m_table->setItem(r, Value, cell(c.value.isEmpty() ? (c.part.isEmpty() ? c.symbol : c.part) : c.value));
        m_table->setItem(r, OnPage, cell(part.page < 0 ? tr("on no page") : m_draft.circuit.pages.at(part.page).name));
        changed += part.changes();
        kept += part.kept;
    }
    if (current >= 0 && current < m_table->rowCount()) {
        m_table->selectRow(current);
    }
    QStringList says{changed == 0 ? tr("All keep their references") : tr("New references: %1").arg(changed)};
    if (kept > 0) {
        says << tr("Locked, or with a name of their own: %1").arg(kept);
    }
    const auto twice = std::ranges::count_if(after, [](int n) { return n > 1; });
    if (twice > 0) {
        says << tr("Still doubled: %1").arg(twice);
    }
    m_status->setText(says.join(QStringLiteral("   ·   ")));
}

void NumberingDialog::done(int result) {
    if (result == Accepted) {
        m_document.endPreview(tr("Number Components"));
    } else {
        m_document.cancelPreview();
    }
    QDialog::done(result);
}

} // namespace bl::ui
