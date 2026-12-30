#include "ui/electrical/ConnectionGrid.h"

#include "doc/Csv.h"
#include "electrical/ConnectionTable.h"

#include <QApplication>
#include <QClipboard>
#include <QCompleter>
#include <QFileDialog>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSortFilterProxyModel>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {
namespace tab = electrical::table;
using electrical::WiringDocument;

using Edits = QMap<int, tab::Cells>;

class Rows : public QAbstractTableModel {
public:
    Rows(WiringDocument& d, QLabel* message, QObject* parent)
        : QAbstractTableModel(parent), document(d), status(message) {
        reload();
        connect(&d, &doc::DocumentBase::modelChanged, this, [this] { reload(); });
    }

    int rowCount(const QModelIndex& = {}) const override {
        return std::max(int(rows.size()), draft.empty() ? 0 : draft.lastKey() + 1) + 1;
    }
    int columnCount(const QModelIndex& = {}) const override { return tab::Count; }
    QVariant headerData(int section, Qt::Orientation axis, int role) const override {
        if (role != Qt::DisplayRole) return {};
        if (axis == Qt::Horizontal) return fields.value(section);
        return section == rowCount() - 1 ? QStringLiteral("+") : QString::number(section + 1);
    }
    Qt::ItemFlags flags(const QModelIndex& i) const override {
        return QAbstractTableModel::flags(i) | Qt::ItemIsEditable;
    }
    QVariant data(const QModelIndex& i, int role) const override {
        if (!i.isValid()) return {};
        if (role == Qt::UserRole && i.row() < document.project().wires.size())
            return document.project().wires[i.row()].id;
        if (role == Qt::ToolTipRole || role == Qt::BackgroundRole) {
            auto it = issues.constFind({i.row(), i.column()});
            if (it != issues.cend()) return role == Qt::ToolTipRole ? QVariant(*it) : QVariant(QColor(230, 75, 55, 115));
            if (i.column() == tab::Signal && i.row() < rows.size()) {
                const auto* s = document.connections().of(document.project().wires[i.row()].id);
                const auto& label = rows[i.row()][tab::Signal];
                if (s && !label.isEmpty() && label != s->name)
                    return role == Qt::ToolTipRole ? QVariant(tr("Another wire names this signal %1.").arg(s->name))
                                                   : QVariant(QColor(230, 160, 40, 120));
                if (s && role == Qt::ToolTipRole) return tr("Connected signal   %1").arg(s->name);
            }
        }
        if (role != Qt::DisplayRole && role != Qt::EditRole) return {};
        auto it = draft.constFind(i.row());
        if (it != draft.cend() && !(*it)[i.column()].isNull()) return (*it)[i.column()];
        if (i.row() >= rows.size()) return {};
        return rows[i.row()][i.column()];
    }

    bool setData(const QModelIndex& i, const QVariant& value, int role) override {
        if (role != Qt::EditRole || !i.isValid()) return false;
        Edits edits;
        edits[i.row()][i.column()] = nonNull(value.toString());
        if (selection) {
            for (const auto& other : selection(i))
                edits[other.row()][other.column()] = nonNull(value.toString());
        }
        apply(edits);
        return true;
    }

    static QString nonNull(const QString& s) { return s.isNull() ? QStringLiteral("") : s; }

    void apply(const Edits& edits) {
        if (edits.empty()) return;
        auto pending = draft;
        for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
            for (int c = 0; c < tab::Count; ++c) {
                if (!it.value()[c].isNull()) pending[it.key()][c] = it.value()[c];
            }
        }
        QList<tab::Row> input;
        for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
            tab::Row row{it.value()};
            row.create = it.key() >= rows.size();
            if (!row.create) row.id = document.project().wires.at(it.key()).id;
            input.append(row);
        }
        auto update = tab::preview(document.project(), input);
        if (!update.issues.empty()) {
            const auto keys = pending.keys();
            if (applyRight(pending, keys, input, update)) return;
            issues.clear();
            for (const auto& problem : update.issues)
                issues.insert({keys.at(problem.row), problem.field}, problem.reason);
            int last = std::max(int(rows.size()), pending.lastKey() + 1);
            bool more = last >= rowCount();
            if (more) beginInsertRows({}, rowCount(), last);
            draft = std::move(pending);
            if (more) endInsertRows();
            emit dataChanged(index(0, 0), index(last, tab::Count - 1));
            const auto& e = update.issues.front();
            status->setText(tr("Pending edits — row %1, %2. %3   Esc discards them.")
                                .arg(keys.at(e.row) + 1).arg(fields[e.field], e.reason));
            return;
        }
        if (update.different()) {
            document.transact(tr("Edit connections"), [&](electrical::Project& p) {
                p = std::move(update.project);
                return true;
            });
        } else reload();
        QStringList made;
        if (!update.devices.empty())
            made << tr("Created %1 device(s)   %2").arg(update.devices.size()).arg(update.devices.mid(0, 8).join(", "));
        if (!update.pins.empty())
            made << tr("Added %1 pin(s)   %2").arg(update.pins.size()).arg(update.pins.mid(0, 8).join(", "));
        if (!made.empty()) status->setText(made.join(QStringLiteral("   ·   ")));
    }

    // One wrong cell holds back its own row only. The others go in, and what is wrong stays below them.
    bool applyRight(const Edits& pending, const QList<int>& keys, const QList<tab::Row>& input, const tab::Preview& tried) {
        QSet<int> wrong;
        for (const auto& problem : tried.issues) wrong.insert(problem.row);
        QList<tab::Row> right;
        int next = int(rows.size());
        for (int i = 0; i < input.size(); ++i) {
            if (wrong.contains(i)) continue;
            right.append(input[i]);
            next += input[i].create;
        }
        if (right.empty()) return false;
        auto update = tab::preview(document.project(), right);
        if (!update.issues.empty() || !update.different()) return false;
        Edits left;
        for (int i = 0; i < input.size(); ++i) {
            if (wrong.contains(i)) left[input[i].create ? next++ : keys[i]] = pending[keys[i]];
        }
        if (!document.transact(tr("Edit connections"), [&](electrical::Project& p) {
                p = std::move(update.project);
                return true;
            })) return false;
        apply(left);
        return true;
    }

    void remove(const QSet<int>& chosen) {
        QSet<QUuid> ids;
        for (int row : chosen) {
            if (row < rows.size()) ids.insert(document.project().wires.at(row).id);
        }
        if (ids.empty()) return;
        try {
            document.transact(tr("Delete wires"), [&](electrical::Project& p) {
                p = electrical::deleteWires(p, ids);
                return true;
            });
        } catch (const std::exception& e) {
            status->setText(QString::fromUtf8(e.what()));
        }
    }

    void reload() {
        auto next = tab::rowsOf(document.project());
        int n = int(next.size()) + 1;
        int was = rowCount();
        if (n > was) beginInsertRows({}, was, n - 1);
        if (n < was) beginRemoveRows({}, n, was - 1);
        rows = std::move(next);
        draft.clear();
        issues.clear();
        if (n > was) endInsertRows();
        if (n < was) endRemoveRows();
        emit dataChanged(index(0, 0), index(n - 1, tab::Count - 1));
        status->setText(document.assemblyProblem().isEmpty()
                            ? tr("%1 wires   ·   Type in the last row to add a wire. New tags create devices.").arg(rows.size())
                            : document.assemblyProblem());
    }
    bool pending() const { return !draft.empty(); }
    std::function<QModelIndexList(QModelIndex)> selection;
    WiringDocument& document;
    QLabel* status;

private:
    QStringList fields = tab::headings();
    QList<tab::Cells> rows;
    Edits draft;
    QHash<QPair<int, int>, QString> issues;
};

class Completion : public QStyledItemDelegate {
public:
    Completion(Rows& r, QObject* parent) : QStyledItemDelegate(parent), rows(r) {}
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override {
        auto* text = new QLineEdit(parent);
        const auto& p = rows.document.project();
        QStringList choices;
        switch (index.column()) {
        case tab::From:
        case tab::To:
            for (auto& d : p.devices) choices << d.tag;
            for (auto& s : p.splices) choices << "@" + s.tag;
            break;
        case tab::FromPin:
        case tab::ToPin: {
            auto tag = index.siblingAtColumn(index.column() - 1).data().toString();
            for (auto& d : p.devices) {
                if (d.tag.compare(tag, Qt::CaseInsensitive)) continue;
                for (auto& pin : d.pins) {
                    choices << pin.number;
                    if (!pin.name.isEmpty()) choices << pin.name;
                }
            }
            break;
        }
        case tab::Type:
            for (auto& t : p.types.wires) choices << t.name;
            for (auto& t : electrical::standardWires().wires) choices << t.name;
            break;
        case tab::Colour:
            for (int i = 0; i < electrical::kColours; ++i)
                choices << electrical::nameOf({electrical::Colour(i), {}});
            break;
        case tab::CableTag:
            for (auto& c : p.cables) choices << c.tag;
            break;
        case tab::Loom:
            for (auto& h : p.harnesses) choices << h.name;
            break;
        default: break;
        }
        auto field = index.column();
        if (field == tab::Number || field == tab::Colour || field == tab::Size) {
            auto normal = text->palette();
            auto warning = normal;
            warning.setColor(QPalette::Base, QColor(148, 41, 35));
            warning.setColor(QPalette::Text, Qt::white);
            auto original = index.data().toString();
            connect(text, &QLineEdit::textEdited, text, [this, text, normal, warning, field, original](QString value) {
                value = value.trimmed();
                QString why;
                if (field == tab::Number && original.compare(value, Qt::CaseInsensitive) &&
                    std::ranges::any_of(rows.document.project().wires, [&](auto& w) {
                        return w.number.compare(value, Qt::CaseInsensitive) == 0;
                    })) why = tr("This number is already in use.");
                if (field == tab::Colour && !value.isEmpty() && !electrical::wireColour(value))
                    why = tr("Enter a colour name or code.");
                if (field == tab::Size && !value.isEmpty() && !electrical::wireSize(value))
                    why = tr("Use a size such as 0.75 mm² or 22 AWG.");
                text->setPalette(why.isEmpty() ? normal : warning);
                text->setToolTip(why);
                rows.status->setText(why);
            });
        }
        if (!choices.empty()) {
            auto* completer = new QCompleter(choices, text);
            completer->setCaseSensitivity(Qt::CaseInsensitive);
            text->setCompleter(completer);
        }
        return text;
    }
private:
    Rows& rows;
};

class Filter : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
        return row == sourceModel()->rowCount() - 1 || QSortFilterProxyModel::filterAcceptsRow(row, parent);
    }
    bool lessThan(const QModelIndex& a, const QModelIndex& b) const override {
        int last = sourceModel()->rowCount() - 1;
        if (a.row() == last || b.row() == last)
            return a.row() != b.row() && (sortOrder() == Qt::AscendingOrder ? b.row() == last : a.row() == last);
        return QSortFilterProxyModel::lessThan(a, b);
    }
};

// Work in visible row order, translating back to project rows only when applying a whole block.
class Grid : public QTableView {
public:
    Grid(WiringDocument& d, QLabel* message, QWidget* parent)
        : QTableView(parent), rows(new Rows(d, message, this)), filter(new Filter(this)) {
        filter->setSourceModel(rows);
        filter->setFilterKeyColumn(-1);
        filter->setFilterCaseSensitivity(Qt::CaseInsensitive);
        filter->setSortCaseSensitivity(Qt::CaseInsensitive);
        filter->setDynamicSortFilter(false);
        setModel(filter);
        setItemDelegate(new Completion(*rows, this));
        setAlternatingRowColors(true);
        setSelectionMode(ExtendedSelection);
        setEditTriggers(DoubleClicked | SelectedClicked | EditKeyPressed | AnyKeyPressed);
        setWordWrap(false);
        verticalHeader()->setDefaultSectionSize(26);
        horizontalHeader()->setDefaultSectionSize(96);
        setColumnWidth(tab::Note, 240);
        sortByColumn(-1, Qt::AscendingOrder);
        setSortingEnabled(true);
        rows->selection = [this](QModelIndex at) {
            QModelIndexList others;
            auto visible = filter->mapFromSource(at);
            if (selectionModel()->isSelected(visible)) {
                for (const auto& i : selectedIndexes())
                    if (i.column() == at.column()) others << filter->mapToSource(i);
            }
            return others;
        };
    }

    void copy() {
        auto selection = selectionModel()->selection();
        if (selection.isEmpty()) return;
        int top = rowCount(), bottom = 0, left = tab::Count, right = 0;
        for (auto& s : selection) {
            top = std::min(top, s.top());
            left = std::min(left, s.left());
            bottom = std::max(bottom, s.bottom());
            right = std::max(right, s.right());
        }
        QStringList lines;
        for (int r = top; r <= bottom; ++r) {
            QStringList cells;
            for (int c = left; c <= right; ++c) {
                auto i = filter->index(r, c);
                cells << (selectionModel()->isSelected(i) ? doc::csv::line({i.data().toString()}) : QString());
            }
            lines << cells.join('\t');
        }
        QApplication::clipboard()->setText(lines.join('\n'));
    }

    void paste() {
        auto block = doc::csv::read("sep=\t\n" + QApplication::clipboard()->text().toUtf8());
        if (!block || block->rows.empty()) {
            rows->status->setText(tr("Copy a rectangular block of cells first."));
            return;
        }
        int r = currentIndex().isValid() ? currentIndex().row() : rowCount() - 1;
        int c = std::max(0, currentIndex().column());
        Edits edits;
        int next = rows->rowCount() - 1;
        for (const auto& line : std::as_const(block->rows)) {
            if (line.size() + c > tab::Count) {
                rows->status->setText(tr("The block is too wide. Start further left or use Import clipboard."));
                return;
            }
            const auto dest = filter->mapToSource(filter->index(r++, 0));
            int row = dest.isValid() && dest.row() < rows->rowCount() - 1 ? dest.row() : next++;
            for (int j = 0; j < line.size(); ++j) edits[row][c + j] = Rows::nonNull(line[j]);
        }
        rows->apply(edits);
    }

    void fill(bool clear) {
        Edits edits;
        for (const auto& range : selectionModel()->selection()) {
            for (int r = range.top() + (clear ? 0 : 1); r <= range.bottom(); ++r) {
                int row = filter->mapToSource(filter->index(r, 0)).row();
                for (int c = range.left(); c <= range.right(); ++c)
                    edits[row][c] = clear ? QStringLiteral("") : Rows::nonNull(filter->index(range.top(), c).data().toString());
            }
        }
        rows->apply(edits);
    }

    void removeRows() {
        QSet<int> chosen;
        for (const auto& i : selectedIndexes()) chosen.insert(filter->mapToSource(i).row());
        rows->remove(chosen);
    }

    void find(const QString& query) {
        if (query.isEmpty()) return;
        int start = currentIndex().row() * tab::Count + currentIndex().column();
        int cells = rowCount() * tab::Count;
        for (int i = 1; i <= cells; ++i) {
            int at = (std::max(-1, start) + i) % cells;
            auto index = filter->index(at / tab::Count, at % tab::Count);
            if (index.data().toString().contains(query, Qt::CaseInsensitive)) {
                setCurrentIndex(index);
                scrollTo(index);
                return;
            }
        }
        rows->status->setText(tr("No matching cell."));
    }

    Rows* rows;
    Filter* filter;
    QLineEdit* search = nullptr;

protected:
    bool event(QEvent* e) override {
        if (e->type() == QEvent::ShortcutOverride || e->type() == QEvent::KeyPress) {
            auto* k = static_cast<QKeyEvent*>(e);
            bool run = e->type() == QEvent::KeyPress;
            if (k->matches(QKeySequence::Copy)) { if (run) copy(); }
            else if (k->matches(QKeySequence::Paste)) { if (run) paste(); }
            else if (k->matches(QKeySequence::Find)) { if (run) search->setFocus(); }
            else if (k->key() == Qt::Key_D && k->modifiers() == Qt::ControlModifier) { if (run) fill(false); }
            else if (k->key() == Qt::Key_Delete && k->modifiers() == Qt::ControlModifier) {
                if (run && !rows->pending()) removeRows();
            } else if (k->key() == Qt::Key_Delete) { if (run) fill(true); }
            else if (rows->pending() && (k->matches(QKeySequence::Undo) || k->key() == Qt::Key_Escape)) {
                if (run) rows->reload();
            } else return QTableView::event(e);
            e->accept();
            return true;
        }
        return QTableView::event(e);
    }

private:
    int rowCount() const { return filter->rowCount(); }
};

} // namespace

QWidget* connectionGrid(WiringDocument& d, QWidget* parent) {
    auto* page = new QWidget(parent);
    auto* layout = new QVBoxLayout(page);
    auto* bar = new QHBoxLayout;
    auto* status = new QLabel;
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    auto* grid = new Grid(d, status, page);
    const auto button = [&](const QString& name, auto action) {
        auto* b = new QPushButton(name);
        bar->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, grid, action);
    };
    auto* filter = new QLineEdit;
    filter->setPlaceholderText(QObject::tr("Filter rows"));
    bar->addWidget(filter);
    QObject::connect(filter, &QLineEdit::textChanged, grid->filter, &Filter::setFilterFixedString);
    grid->search = new QLineEdit;
    grid->search->setPlaceholderText(QObject::tr("Find text"));
    bar->addWidget(grid->search);
    const auto find = [grid] { grid->find(grid->search->text()); };
    QObject::connect(grid->search, &QLineEdit::returnPressed, grid, find);
    button(QObject::tr("Find next"), find);
    button(QObject::tr("Fill down"), [grid] { grid->fill(false); });
    auto* files = new QHBoxLayout;
    layout->addLayout(bar);
    layout->addWidget(grid, 1);
    layout->addLayout(files);
    bar = files;
    const auto ready = [grid, status] {
        if (!grid->rows->pending()) return true;
        status->setText(QObject::tr("Correct the highlighted cells or press Esc in the table first."));
        return false;
    };
    button(QObject::tr("Delete wires"), [grid, ready] { if (ready()) grid->removeRows(); });
    button(QObject::tr("Import CSV…"), [page, &d, status, ready] {
        if (!ready()) return;
        auto path = QFileDialog::getOpenFileName(page, QObject::tr("Import connections"), {},
                                                 QObject::tr("Tables (*.csv *.tsv *.txt)"));
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) status->setText(file.errorString());
        else importConnections(d, file.readAll(), page);
    });
    button(QObject::tr("Import clipboard…"), [page, &d, ready] {
        if (ready()) importConnections(d, QApplication::clipboard()->text().toUtf8(), page);
    });
    button(QObject::tr("Export CSV…"), [page, &d, status, ready] {
        if (!ready()) return;
        auto path = QFileDialog::getSaveFileName(page, QObject::tr("Export connections"), {},
                                                 QObject::tr("CSV tables (*.csv)"));
        if (path.isEmpty()) return;
        QSaveFile output(path);
        auto bytes = tab::csvOf(d.project());
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
            status->setText(output.errorString());
        else status->setText(QObject::tr("Saved %1").arg(path));
    });
    files->addWidget(status, 1);
    page->setFocusProxy(grid);
    return page;
}

} // namespace bl::ui
