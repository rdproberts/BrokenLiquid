#include "ui/board/PartsDialog.h"

#include "board/Component.h"
#include "board/Numbering.h"
#include "board/PageEdit.h"
#include "board/PartsTable.h"
#include "ui/electrical/TableGrid.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QPushButton>
#include <QSaveFile>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

namespace column = board::column;

// The table as a model. It works on a copy of the design, which the document shows as a preview.
class PartsRows : public TableRows {
public:
    PartsRows(board::BoardDocument& d, QLabel* message, QObject* parent) : TableRows(message, parent), document(d), draft(d.design()) { load(); }

    int rowCount(const QModelIndex& = {}) const override { return static_cast<int>(rows.size()); }
    int columnCount(const QModelIndex& = {}) const override { return static_cast<int>(columns.size()); }

    QVariant headerData(int section, Qt::Orientation axis, int role) const override {
        if (role != Qt::DisplayRole) {
            return {};
        }
        return axis == Qt::Horizontal ? QVariant(columns.value(section).title) : QVariant(section + 1);
    }

    Qt::ItemFlags flags(const QModelIndex& i) const override {
        const board::PartsColumn& c = columns.at(i.column());
        Qt::ItemFlags f = QAbstractTableModel::flags(i);
        if (c.key == column::kDoNotFit) {
            return f | Qt::ItemIsUserCheckable;
        }
        const bool own = c.key == column::kReferences && rows[static_cast<std::size_t>(i.row())].components().size() == 1;
        return c.editable || own ? f | Qt::ItemIsEditable : f;
    }

    QVariant data(const QModelIndex& i, int role) const override {
        if (!i.isValid()) {
            return {};
        }
        const board::PartsRow& row = rows[static_cast<std::size_t>(i.row())];
        const QString& key = columns.at(i.column()).key;
        const auto wrong = m_wrong.constFind({row.first().id, key});
        const bool bad = wrong != m_wrong.cend();
        switch (role) {
        case Qt::CheckStateRole: return key == column::kDoNotFit ? QVariant(row.fitted ? Qt::Unchecked : Qt::Checked) : QVariant();
        case Qt::DisplayRole:
            if (key == column::kDoNotFit) {
                return bad ? wrong->first : QString();
            }
            [[fallthrough]];
        case Qt::EditRole:
            if (bad) {
                return wrong->first;
            }
            return key == column::kDoNotFit ? (row.fitted ? tr("No") : tr("Yes")) : board::cellOf(draft, row, key);
        case Qt::BackgroundRole: return bad ? QVariant(QColor(230, 75, 55, 115)) : QVariant();
        case Qt::ForegroundRole:
            if (key == column::kReferences && !problemOf(row).isEmpty()) {
                return QColor(214, 58, 42);
            }
            return row.fitted ? QVariant() : QVariant(QColor(140, 140, 140));
        case Qt::ToolTipRole: return bad ? wrong->second : key == column::kReferences ? told(row) : QVariant();
        default: return {};
        }
    }

    bool setData(const QModelIndex& i, const QVariant& value, int role) override {
        if (role == Qt::CheckStateRole) {
            return TableRows::setData(i, value.toInt() == Qt::Checked ? QStringLiteral("yes") : QStringLiteral("no"), Qt::EditRole);
        }
        return TableRows::setData(i, value, role);
    }

    // What is right goes in. A cell that is not stays red with what was typed, and the reason.
    void apply(const CellEdits& edits) override {
        if (edits.isEmpty()) {
            return;
        }
        board::Design next = draft;
        QString first;
        bool changed = false;
        for (const auto& [r, cells] : edits.asKeyValueRange()) {
            if (r < 0 || r >= rowCount()) {
                continue;
            }
            const QList<QUuid> components = rows[static_cast<std::size_t>(r)].components();
            for (const auto& [c, text] : cells.asKeyValueRange()) {
                const QString& key = columns.at(c).key;
                const std::pair<QUuid, QString> cell{components.front(), key};
                m_wrong.remove(cell);
                if (index(r, c).data(Qt::EditRole).toString() == text) {
                    continue; // a block that is pasted has the fixed columns too
                }
                if (const QString problem = board::setCell(next, components, key, text); problem.isEmpty()) {
                    changed = true;
                } else {
                    m_wrong.insert(cell, {text, problem});
                    first = first.isEmpty() ? problem : first;
                }
            }
        }
        if (changed) {
            m_before.append(draft);
            take(std::move(next));
        } else {
            emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
        }
        if (told_) {
            told_();
        }
        if (!first.isEmpty()) {
            status->setText(tr("%1 Esc takes back what is red.").arg(first));
        }
    }

    bool pending() const override { return !m_wrong.isEmpty(); }
    void discard() override {
        m_wrong.clear();
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
        if (told_) {
            told_();
        }
    }
    bool changed() const { return !m_before.isEmpty(); }
    bool undo() override {
        if (m_before.isEmpty()) {
            return false;
        }
        take(m_before.takeLast());
        if (told_) {
            told_();
        }
        return true;
    }

    // "100n" finds "0.1 µF" as well.
    bool matches(int row, const QString& filter) const override {
        const electrical::PartValue& value = rows[static_cast<std::size_t>(row)].value;
        if (value.amount) {
            const auto wanted = electrical::valueOf(filter, value.quantity);
            if (wanted.amount == value.amount && wanted.quantity == value.quantity && wanted.rest.isEmpty()) {
                return true;
            }
        }
        return TableRows::matches(row, filter);
    }
    int compare(const QModelIndex& a, const QModelIndex& b) const override {
        return board::compareCells(draft, rows[static_cast<std::size_t>(a.row())], rows[static_cast<std::size_t>(b.row())], columns.at(a.column()).key);
    }

    void change(const std::function<void(board::Design&)>& what) { // anything but the cells
        board::Design next = draft;
        what(next);
        m_before.append(draft);
        take(std::move(next));
        if (told_) {
            told_();
        }
    }
    void setGrouped(bool on) {
        m_grouped = on;
        m_wrong.clear();
        before_();
        beginResetModel();
        load();
        endResetModel();
        after_();
        if (told_) {
            told_();
        }
    }
    QStringList shown() const {
        QStringList keys;
        for (const board::PartsColumn& c : columns) {
            keys << c.key;
        }
        return keys;
    }

    board::BoardDocument& document;
    board::Design draft;
    std::vector<board::PartsRow> rows; // point into the draft
    QList<board::PartsColumn> columns;
    std::function<void()> told_, before_ = [] {}, after_ = [] {}; // after a change; and around the rows being others

private:
    QString problemOf(const board::PartsRow& row) const {
        for (const QUuid& id : row.components()) {
            if (const auto it = m_problems.constFind(id); it != m_problems.cend()) {
                return *it;
            }
        }
        return {};
    }
    QVariant told(const board::PartsRow& row) const {
        const QString problem = problemOf(row);
        return problem.isEmpty() ? row.references.join(QStringLiteral(", ")) : problem;
    }

    void load() {
        rows = board::partsOf(draft, true, m_grouped ? board::PartsBy::Kind : board::PartsBy::Part);
        const QList<board::PartsColumn> all = board::partsColumns(draft);
        QStringList keys = draft.list.columns;
        if (!keys.contains(column::kReferences)) { // or nobody knows what a row is
            keys.prepend(column::kReferences);
        }
        if (!keys.contains(column::kDoNotFit)) {
            keys.append(column::kDoNotFit);
        }
        columns.clear();
        for (const QString& key : std::as_const(keys)) {
            const auto it = std::ranges::find_if(all, [&](const board::PartsColumn& c) { return c.key.compare(key, Qt::CaseInsensitive) == 0; });
            columns.append(it == all.end() ? board::PartsColumn{key, board::titleOf(key), true} : *it);
        }
        m_problems = board::referenceProblems(draft.circuit);
    }

    // The rows stay where they are, whatever their new values are: nobody finds a row again that jumps away while it is edited.
    void take(board::Design next) {
        QHash<QUuid, std::size_t> place;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            for (const QUuid& id : rows[i].components()) {
                place.insert(id, i);
            }
        }
        const QStringList keys = shown();
        const std::size_t count = rows.size();
        before_();
        beginResetModel();
        draft = std::move(next);
        load();
        const auto first = [&](const board::PartsRow& row) {
            std::size_t at = count;
            for (const board::PartUse& use : row.uses) {
                at = std::min(at, place.value(use.component->id, count));
            }
            return at;
        };
        std::ranges::stable_sort(rows, {}, first);
        endResetModel();
        after_();
        document.preview([this](board::Design& d) { d = draft; });
    }

    QList<board::Design> m_before;
    QHash<std::pair<QUuid, QString>, std::pair<QString, QString>> m_wrong; // by component and column: what was typed, and why not
    QHash<QUuid, QString> m_problems;
    bool m_grouped = true;
};

namespace {

// Footprints are chosen from those the parts can have.
class FootprintChoice : public QStyledItemDelegate {
public:
    FootprintChoice(PartsRows& rows, QObject* parent) : QStyledItemDelegate(parent), m_rows(rows) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const auto* proxy = static_cast<const QSortFilterProxyModel*>(index.model());
        const QModelIndex at = proxy->mapToSource(index);
        if (m_rows.columns.at(at.column()).key != column::kFootprint) {
            return QStyledItemDelegate::createEditor(parent, option, index);
        }
        auto* box = new QComboBox(parent);
        const board::Component& c = m_rows.rows[static_cast<std::size_t>(at.row())].first();
        QStringList names;
        if (const auto part = m_rows.draft.parts.value(c.part)) {
            for (const board::FootprintChoice& f : part->footprints) {
                names << f.footprint;
            }
        } else {
            names = QStringList{QString()} + m_rows.draft.footprints.keys();
        }
        if (!names.contains(c.footprint)) {
            names << c.footprint;
        }
        box->addItems(names);
        return box;
    }
    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        if (auto* box = qobject_cast<QComboBox*>(editor)) {
            box->setCurrentText(index.data(Qt::EditRole).toString());
            return;
        }
        QStyledItemDelegate::setEditorData(editor, index);
    }
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override {
        if (const auto* box = qobject_cast<QComboBox*>(editor)) {
            model->setData(index, box->currentText(), Qt::EditRole);
            return;
        }
        QStyledItemDelegate::setModelData(editor, model, index);
    }

private:
    PartsRows& m_rows;
};

} // namespace

PartsDialog::PartsDialog(board::BoardDocument& document, std::function<void(const QList<QUuid>&)> show, QWidget* parent)
    : QDialog(parent), m_document(document), m_show(std::move(show)), m_group(new QCheckBox(tr("Group the same parts"))), m_columns(new QToolButton),
      m_status(new QLabel), m_remarks(new QLabel) {
    setWindowTitle(tr("Parts List"));
    setObjectName(QStringLiteral("PartsDialog"));
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    m_remarks->setTextFormat(Qt::PlainText);
    m_remarks->setWordWrap(true);
    m_remarks->setObjectName(QStringLiteral("PartsRemarks"));
    m_remarks->setStyleSheet(QStringLiteral("color: #C2701A"));
    m_rows = new PartsRows(document, m_status, this);
    m_grid = new TableGrid(m_rows, this);
    m_grid->setItemDelegate(new FootprintChoice(*m_rows, m_grid));
    m_group->setChecked(true);
    m_group->setToolTip(tr("One row for all parts that are the same, or one for each part"));
    m_columns->setText(tr("Columns"));
    m_columns->setPopupMode(QToolButton::InstantPopup);
    m_columns->setMenu(new QMenu(m_columns));

    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout;
    bar->addWidget(m_group);
    addTableTools(m_grid, bar, tr("Filter: a text, or a value such as 100n"));
    bar->addWidget(m_columns);
    layout->addLayout(bar);
    layout->addWidget(m_grid, 1);
    layout->addWidget(m_remarks);
    layout->addWidget(m_status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_put = buttons->addButton(tr("Put on New Page"), QDialogButtonBox::ActionRole);
    m_put->setToolTip(tr("Adds a page with this list as a table, or as many as it needs"));
    QPushButton* csv = buttons->addButton(tr("Export CSV…"), QDialogButtonBox::ActionRole);
    for (QPushButton* b : {m_put, csv, buttons->button(QDialogButtonBox::Ok), buttons->button(QDialogButtonBox::Cancel)}) {
        b->setAutoDefault(false); // Enter belongs to the table
    }
    layout->addWidget(buttons);
    resize(980, 520);

    connect(m_group, &QCheckBox::toggled, this, [this](bool on) { m_rows->setGrouped(on); });
    connect(m_columns->menu(), &QMenu::aboutToShow, this, &PartsDialog::showColumns);
    connect(m_put, &QPushButton::clicked, this, &PartsDialog::putOnPage);
    connect(csv, &QPushButton::clicked, this, &PartsDialog::exportCsv);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(&document, &doc::DocumentBase::modelChanged, this, [this] {
        if (!m_document.previewing() && isVisible()) {
            reject(); // a script or an assistant has changed it: what stands here is not what it is
        }
    });

    m_rows->told_ = [this] { refresh(); };
    // The rows are others after a change: the selection goes on with the parts it had.
    m_rows->before_ = [this] {
        QSet<QUuid> chosen;
        for (const int row : m_grid->chosenRows()) {
            for (const QUuid& id : m_rows->rows[static_cast<std::size_t>(row)].components()) {
                chosen.insert(id);
            }
        }
        const QModelIndex at = m_grid->filter->mapToSource(m_grid->currentIndex());
        const QUuid current = at.isValid() ? m_rows->rows[static_cast<std::size_t>(at.row())].first().id : QUuid();
        m_rows->after_ = [this, chosen, current, column = at.column()] { keepSelection(chosen, current, column); };
    };
    connect(m_grid->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        if (m_quiet || !m_show) {
            return;
        }
        QList<QUuid> all;
        for (const int row : m_grid->chosenRows()) {
            all += m_rows->rows[static_cast<std::size_t>(row)].components();
        }
        m_show(all);
    });
    QHeaderView* head = m_grid->horizontalHeader();
    head->setSectionsMovable(true);
    connect(head, &QHeaderView::sectionMoved, this, [this, head](int, int from, int to) {
        const QSignalBlocker quiet(head);
        head->moveSection(to, from); // the columns themselves change places instead
        QStringList keys = m_rows->shown();
        keys.move(from, to);
        QMetaObject::invokeMethod(this, [this, keys] { m_rows->change([&](board::Design& d) { d.list.columns = keys; }); }, Qt::QueuedConnection);
    });
    refresh();
    m_grid->resizeColumnsToContents();
    for (int c = 0; c < m_rows->columnCount(); ++c) {
        m_grid->setColumnWidth(c, std::clamp(m_grid->columnWidth(c) + 12, 70, 260));
    }
    m_grid->setFocus();
}

PartsDialog::~PartsDialog() { m_document.cancelPreview(); }

void PartsDialog::group(bool on) { m_group->setChecked(on); }

void PartsDialog::done(int result) {
    if (result == Accepted) {
        m_grid->setFocus(); // a cell that is still being typed in is taken
        if (m_rows->pending()) {
            m_status->setText(tr("Correct the red cells, or press Esc in the table to take them back."));
            return;
        }
        m_document.endPreview(tr("Edit Parts"));
    } else {
        m_document.cancelPreview();
    }
    QDialog::done(result);
}

// A single key does not throw away what has been typed into a whole table.
void PartsDialog::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && m_rows->changed()) {
        m_status->setText(tr("Cancel leaves without the changes made here. Ctrl+Z in the table takes back the last one."));
        return;
    }
    QDialog::keyPressEvent(event);
}

void PartsDialog::keepSelection(const QSet<QUuid>& components, const QUuid& current, int column) {
    m_quiet = true;
    QItemSelection selection;
    QModelIndex at;
    column = std::clamp(column, 0, std::max(0, m_rows->columnCount() - 1));
    for (int r = 0; r < m_grid->filter->rowCount(); ++r) {
        const auto& row = m_rows->rows[static_cast<std::size_t>(m_grid->filter->mapToSource(m_grid->filter->index(r, 0)).row())];
        const QList<QUuid> all = row.components();
        const QModelIndex cell = m_grid->filter->index(r, column);
        if (std::ranges::any_of(all, [&](const QUuid& id) { return components.contains(id); })) {
            selection.select(cell, cell);
        }
        if (all.contains(current)) {
            at = cell;
        }
    }
    if (at.isValid()) {
        m_grid->selectionModel()->setCurrentIndex(at, QItemSelectionModel::NoUpdate);
    }
    m_grid->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
    m_quiet = false;
}

void PartsDialog::choose(const QSet<QUuid>& components) {
    QUuid first;
    for (int r = 0; r < m_grid->filter->rowCount() && first.isNull(); ++r) {
        for (const QUuid& id : m_rows->rows[static_cast<std::size_t>(m_grid->filter->mapToSource(m_grid->filter->index(r, 0)).row())].components()) {
            first = components.contains(id) ? id : first;
        }
    }
    keepSelection(components, first, 0);
    m_grid->scrollTo(m_grid->currentIndex(), QAbstractItemView::PositionAtCenter);
}

void PartsDialog::refresh() {
    int parts = 0, left = 0;
    for (const board::PartsRow& row : m_rows->rows) {
        parts += static_cast<int>(row.uses.size());
        left += row.fitted ? 0 : static_cast<int>(row.uses.size());
    }
    QStringList says{tr("Parts: %1").arg(parts), tr("Rows: %1").arg(m_rows->rowCount())};
    if (left > 0) {
        says << tr("Not fitted: %1").arg(left);
    }
    m_status->setText(says.join(QStringLiteral("   ·   ")));
    QStringList remarks;
    if (const QStringList doubled = board::doubledReferences(m_rows->draft.circuit); !doubled.isEmpty()) {
        remarks << tr("Several parts have the same reference: %1.").arg(doubled.mid(0, 12).join(QStringLiteral(", ")));
    }
    // Of the list as it is on pages and in files, grouped or not here.
    remarks += board::remarksOn(m_rows->draft, board::partsOf(m_rows->draft), m_rows->shown());
    m_remarks->setText(remarks.join(QLatin1Char('\n')));
    m_remarks->setVisible(!remarks.isEmpty());
    const auto tables = board::partsTables(m_rows->draft);
    m_put->setEnabled(!m_rows->rows.empty() && (tables.empty() || tables.back().left > 0));
}

void PartsDialog::showColumns() {
    QMenu* menu = m_columns->menu();
    menu->clear();
    const board::PartsSetup setup = m_rows->draft.list;
    for (const board::PartsColumn& c : board::partsColumns(m_rows->draft)) {
        QAction* action = menu->addAction(c.title);
        action->setCheckable(true);
        action->setChecked(setup.columns.contains(c.key, Qt::CaseInsensitive));
        connect(action, &QAction::triggered, this, [this, key = c.key](bool on) {
            m_rows->change([&](board::Design& d) {
                d.list.columns.removeIf([&](const QString& k) { return k.compare(key, Qt::CaseInsensitive) == 0; });
                if (on) {
                    d.list.columns.append(key);
                }
            });
        });
    }
    menu->addSeparator();
    menu->addAction(tr("New Column…"), this, [this] {
        const QString name = QInputDialog::getText(this, tr("New Column"), tr("What it says of the parts, such as Tolerance:")).simplified();
        if (!name.isEmpty()) {
            m_rows->change([&](board::Design& d) {
                if (!d.list.columns.contains(name, Qt::CaseInsensitive)) {
                    d.list.columns.append(name);
                }
            });
        }
    });
    menu->addSeparator();
    QAction* all = menu->addAction(tr("List Parts That Are Not Fitted"));
    all->setToolTip(tr("On pages and in files, in rows of their own at the end"));
    all->setCheckable(true);
    all->setChecked(setup.notFitted);
    connect(all, &QAction::triggered, this, [this](bool on) { m_rows->change([on](board::Design& d) { d.list.notFitted = on; }); });
}

void PartsDialog::putOnPage() {
    int made = 0;
    m_rows->change([&](board::Design& d) { made = static_cast<int>(board::addTablePages(d).size()); });
    m_status->setText(tr("Pages added at the end: %1").arg(made));
}

void PartsDialog::exportCsv() {
    const QFileInfo own(m_document.filePath());
    const QString name = tr("%1 parts.csv").arg(m_document.title());
    const QString path = QFileDialog::getSaveFileName(this, tr("Export Parts List"), own.exists() ? own.dir().filePath(name) : name, tr("CSV tables (*.csv)"));
    if (path.isEmpty()) {
        return;
    }
    QSaveFile file(path);
    const QByteArray bytes = board::partsCsv(m_rows->draft, m_rows->draft.list);
    const bool saved = file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
    m_status->setText(saved ? tr("Saved %1").arg(path) : tr("%1 could not be saved: %2").arg(path, file.errorString()));
}

} // namespace bl::ui
