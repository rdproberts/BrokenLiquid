#include "ui/electrical/TableGrid.h"

#include "doc/Csv.h"

#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>

#include <algorithm>

namespace bl::ui {
namespace {
QString nonNull(const QString& s) { return s.isNull() ? QStringLiteral("") : s; }
} // namespace

bool TableRows::matches(int row, const QString& filter) const {
    for (int c = 0; c < columnCount(); ++c)
        if (index(row, c).data().toString().contains(filter, Qt::CaseInsensitive)) return true;
    return false;
}

int TableRows::compare(const QModelIndex& a, const QModelIndex& b) const {
    return a.data().toString().compare(b.data().toString(), Qt::CaseInsensitive);
}

bool TableRows::setData(const QModelIndex& i, const QVariant& value, int role) {
    if (role != Qt::EditRole || !i.isValid()) return false;
    CellEdits edits;
    edits[i.row()][i.column()] = nonNull(value.toString());
    if (selection) {
        for (const auto& other : selection(i)) edits[other.row()][other.column()] = nonNull(value.toString());
    }
    apply(edits);
    return true;
}

TableFilter::TableFilter(TableRows* rows, QObject* parent) : QSortFilterProxyModel(parent), m_rows(rows) {
    setSourceModel(rows);
    setDynamicSortFilter(false);
}

void TableFilter::setText(const QString& text) {
    beginFilterChange();
    m_text = text.trimmed();
    endFilterChange();
}

bool TableFilter::filterAcceptsRow(int row, const QModelIndex&) const {
    return m_text.isEmpty() || row >= m_rows->rowCount() - m_rows->spare() || m_rows->matches(row, m_text);
}

bool TableFilter::lessThan(const QModelIndex& a, const QModelIndex& b) const {
    const int last = m_rows->rowCount() - m_rows->spare();
    if (a.row() >= last || b.row() >= last)
        return a.row() != b.row() && (sortOrder() == Qt::AscendingOrder ? b.row() >= last : a.row() >= last);
    return m_rows->compare(a, b) < 0;
}

TableGrid::TableGrid(TableRows* r, QWidget* parent) : QTableView(parent), rows(r), filter(new TableFilter(r, this)) {
    setModel(filter);
    setAlternatingRowColors(true);
    setSelectionMode(ExtendedSelection);
    setEditTriggers(DoubleClicked | SelectedClicked | EditKeyPressed | AnyKeyPressed);
    setWordWrap(false);
    verticalHeader()->setDefaultSectionSize(26);
    horizontalHeader()->setDefaultSectionSize(96);
    sortByColumn(-1, Qt::AscendingOrder);
    setSortingEnabled(true);
    rows->selection = [this](QModelIndex at) {
        QModelIndexList others;
        if (selectionModel()->isSelected(filter->mapFromSource(at))) {
            for (const auto& i : selectedIndexes())
                if (i.column() == at.column()) others << filter->mapToSource(i);
        }
        return others;
    };
}

void TableGrid::copy() {
    const auto selection = selectionModel()->selection();
    if (selection.isEmpty()) return;
    int top = filter->rowCount(), bottom = 0, left = filter->columnCount(), right = 0;
    for (const auto& s : selection) {
        top = std::min(top, s.top());
        left = std::min(left, s.left());
        bottom = std::max(bottom, s.bottom());
        right = std::max(right, s.right());
    }
    QStringList lines;
    for (int r = top; r <= bottom; ++r) {
        QStringList cells;
        for (int c = left; c <= right; ++c) {
            const auto i = filter->index(r, c);
            cells << (selectionModel()->isSelected(i) ? doc::csv::line({i.data(Qt::EditRole).toString()}) : QString());
        }
        lines << cells.join('\t');
    }
    QApplication::clipboard()->setText(lines.join('\n'));
}

void TableGrid::paste() {
    const auto block = doc::csv::read("sep=\t\n" + QApplication::clipboard()->text().toUtf8());
    if (!block || block->rows.empty()) {
        rows->status->setText(TableRows::tr("Copy a rectangular block of cells first."));
        return;
    }
    const int fixed = rows->rowCount() - rows->spare();
    int r = currentIndex().isValid() ? currentIndex().row() : rows->spare() > 0 ? filter->rowCount() - 1 : 0;
    const int c = std::max(0, currentIndex().column());
    CellEdits edits;
    int next = fixed, over = 0;
    for (const auto& line : std::as_const(block->rows)) {
        if (line.size() + c > filter->columnCount()) {
            rows->status->setText(rows->tooWide());
            return;
        }
        const auto dest = filter->mapToSource(filter->index(r++, 0));
        if (!(dest.isValid() && dest.row() < fixed) && rows->spare() == 0) {
            ++over;
            continue;
        }
        const int row = dest.isValid() && dest.row() < fixed ? dest.row() : next++;
        for (int j = 0; j < line.size(); ++j) edits[row][c + j] = nonNull(line[j]);
    }
    rows->apply(edits);
    if (over > 0)
        rows->status->setText(TableRows::tr("%n row(s) of the block had no row left below, and were left out.", nullptr, over));
}

void TableGrid::fill(bool clear) {
    CellEdits edits;
    for (const auto& range : selectionModel()->selection()) {
        for (int r = range.top() + (clear ? 0 : 1); r <= range.bottom(); ++r) {
            const int row = filter->mapToSource(filter->index(r, 0)).row();
            for (int c = range.left(); c <= range.right(); ++c)
                edits[row][c] = clear ? QStringLiteral("") : nonNull(filter->index(range.top(), c).data(Qt::EditRole).toString());
        }
    }
    rows->apply(edits);
}

QSet<int> TableGrid::chosenRows() const {
    QSet<int> chosen;
    for (const auto& i : selectedIndexes()) chosen.insert(filter->mapToSource(i).row());
    return chosen;
}

void TableGrid::removeRows() { rows->remove(chosenRows()); }

void TableGrid::find(const QString& query) {
    if (query.isEmpty()) return;
    const int columns = filter->columnCount(), cells = filter->rowCount() * columns;
    const int start = currentIndex().row() * columns + currentIndex().column();
    for (int i = 1; i <= cells; ++i) {
        const int at = (std::max(-1, start) + i) % cells;
        const auto index = filter->index(at / columns, at % columns);
        if (!isColumnHidden(index.column()) && index.data().toString().contains(query, Qt::CaseInsensitive)) {
            setCurrentIndex(index);
            scrollTo(index);
            return;
        }
    }
    rows->status->setText(TableRows::tr("No matching cell."));
}

bool TableGrid::event(QEvent* e) {
    if (e->type() != QEvent::ShortcutOverride && e->type() != QEvent::KeyPress) return QTableView::event(e);
    auto* k = static_cast<QKeyEvent*>(e);
    const bool run = e->type() == QEvent::KeyPress;
    if (k->matches(QKeySequence::Copy)) { if (run) copy(); }
    else if (k->matches(QKeySequence::Paste)) { if (run) paste(); }
    else if (k->matches(QKeySequence::Find) && search) { if (run) search->setFocus(); }
    else if (k->key() == Qt::Key_D && k->modifiers() == Qt::ControlModifier) { if (run) fill(false); }
    else if (k->key() == Qt::Key_Delete && k->modifiers() == Qt::ControlModifier) {
        if (run && !rows->pending()) removeRows();
    } else if (k->key() == Qt::Key_Delete) { if (run) fill(true); }
    else if (rows->pending() && (k->matches(QKeySequence::Undo) || k->key() == Qt::Key_Escape)) {
        if (run) rows->discard();
    } else if (k->matches(QKeySequence::Undo)) {
        if (run && !rows->undo()) return QTableView::event(e);
    } else return QTableView::event(e);
    e->accept();
    return true;
}

void addTableTools(TableGrid* grid, QBoxLayout* bar, const QString& filterHint) {
    auto* filter = new QLineEdit;
    filter->setPlaceholderText(filterHint);
    filter->setClearButtonEnabled(true);
    bar->addWidget(filter);
    QObject::connect(filter, &QLineEdit::textChanged, grid->filter, &TableFilter::setText);
    grid->search = new QLineEdit;
    grid->search->setPlaceholderText(QObject::tr("Find text"));
    bar->addWidget(grid->search);
    const auto find = [grid] { grid->find(grid->search->text()); };
    QObject::connect(grid->search, &QLineEdit::returnPressed, grid, find);
    const auto button = [&](const QString& name, auto action) {
        auto* b = new QPushButton(name);
        b->setAutoDefault(false);
        bar->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, grid, action);
    };
    button(QObject::tr("Find Next"), find);
    button(QObject::tr("Fill Down"), [grid] { grid->fill(false); });
}

} // namespace bl::ui
