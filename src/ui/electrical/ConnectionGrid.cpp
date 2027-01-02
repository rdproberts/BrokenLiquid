#include "ui/electrical/ConnectionGrid.h"

#include "doc/Csv.h"
#include "electrical/ConnectionTable.h"
#include "ui/electrical/TableGrid.h"

#include <QApplication>
#include <QClipboard>
#include <QCompleter>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {
namespace tab = electrical::table;
using electrical::WiringDocument;

using Edits = QMap<int, tab::Cells>;

class Rows : public TableRows {
public:
    Rows(WiringDocument& d, QLabel* message, QObject* parent)
        : TableRows(message, parent), document(d) {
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

    int spare() const override { return 1; }
    QString tooWide() const override { return tr("The block is too wide. Start further left or use Import clipboard."); }

    void apply(const CellEdits& edits) override {
        Edits rows;
        for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
            for (auto cell = it->cbegin(); cell != it->cend(); ++cell) rows[it.key()][cell.key()] = cell.value();
        }
        take(rows);
    }

    void take(const Edits& edits) {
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
        take(left);
        return true;
    }

    void remove(const QSet<int>& chosen) override {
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
    bool pending() const override { return !draft.empty(); }
    void discard() override { reload(); }
    WiringDocument& document;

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

} // namespace

void selectWires(QTableView& table, const QSet<QUuid>& wires) {
    const auto& model = *table.model();
    QItemSelection rows;
    QModelIndex first;
    for (int i = 0; i < model.rowCount(); ++i) {
        const auto at = model.index(i, 0);
        if (!wires.contains(at.data(Qt::UserRole).toUuid())) continue;
        if (!first.isValid()) first = at;
        rows.select(at, model.index(i, model.columnCount() - 1));
    }
    if (first.isValid()) {
        table.selectionModel()->setCurrentIndex(first, QItemSelectionModel::NoUpdate);
        table.scrollTo(first, QAbstractItemView::PositionAtCenter);
    }
    table.selectionModel()->select(rows, QItemSelectionModel::ClearAndSelect);
}

QWidget* connectionGrid(WiringDocument& d, QWidget* parent) {
    auto* page = new QWidget(parent);
    auto* layout = new QVBoxLayout(page);
    auto* bar = new QHBoxLayout;
    auto* status = new QLabel;
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    auto* rows = new Rows(d, status, page);
    auto* grid = new TableGrid(rows, page);
    grid->setObjectName("connectionGrid");
    grid->setItemDelegate(new Completion(*rows, grid));
    grid->setColumnWidth(tab::Note, 240);
    addTableTools(grid, bar, QObject::tr("Filter rows"));
    const auto button = [&](const QString& name, auto action) {
        auto* b = new QPushButton(name);
        bar->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, grid, action);
    };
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
    button(QObject::tr("Delete Wires"), [grid, ready] { if (ready()) grid->removeRows(); });
    button(QObject::tr("Import CSV…"), [page, &d, status, ready] {
        if (!ready()) return;
        auto path = QFileDialog::getOpenFileName(page, QObject::tr("Import connections"), {},
                                                 QObject::tr("Tables (*.csv *.tsv *.txt)"));
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) status->setText(file.errorString());
        else importConnections(d, file.readAll(), page);
    });
    button(QObject::tr("Import Clipboard…"), [page, &d, ready] {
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
    files->addWidget(wiringFiles(d, page, ready));
    files->addWidget(status, 1);
    page->setFocusProxy(grid);
    return page;
}

} // namespace bl::ui
