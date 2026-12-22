#include "ui/ConfigurationsDialog.h"

#include "doc/Configurations.h"
#include "doc/Document.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

using Rows = std::vector<doc::Configuration>;

class Table : public QDialog {
public:
    Table(const doc::PartModel& model, QWidget* parent) : QDialog(parent), m_model(model) {
        setWindowTitle(tr("Configurations"));
        resize(760, 360);
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(tr("Select the row to activate. Leave a cell blank to use the part value.")));
        auto* tools = new QHBoxLayout;
        layout->addLayout(tools);
        const auto button = [&](const QString& label, auto action) {
            auto* b = new QPushButton(label);
            tools->addWidget(b);
            connect(b, &QPushButton::clicked, this, action);
        };
        button(tr("Add row"), [this] {
            const int i = grid->rowCount();
            grid->insertRow(i);
            grid->setItem(i, 0, new QTableWidgetItem(tr("Configuration %1").arg(i + 1)));
            grid->setCurrentCell(i, 0);
            grid->editItem(grid->item(i, 0));
        });
        button(tr("Remove row"), [this] {
            if (grid->rowCount() > 1) {
                grid->removeRow(grid->currentRow());
            }
        });
        button(tr("Add column…"), [this] {
            bool ok = false; // Cancel still returns the first item
            const auto key = QInputDialog::getItem(this, tr("Add column"),
                tr("Choose a value or enter property:Name"), doc::configurationColumns(m_model), 0, true, &ok).trimmed();
            if (ok && !key.isEmpty()) {
                grid->setCurrentCell(std::max(0, grid->currentRow()), column(key));
            }
        });
        button(tr("Remove column"), [this] {
            if (grid->currentColumn() > 0) {
                grid->removeColumn(grid->currentColumn());
            }
        });
        tools->addStretch();
        button(tr("Import CSV…"), [this] {
            const auto path = QFileDialog::getOpenFileName(this, tr("Read configurations"), {}, tr("CSV (*.csv)"));
            if (path.isEmpty()) {
                return;
            }
            Rows rows;
            QString error;
            if (doc::readConfigurations(m_model, path, rows, error)) {
                fill(rows);
            }
            message->setText(error);
        });
        button(tr("Export CSV…"), [this] {
            if (!validate()) {
                return;
            }
            const auto path = QFileDialog::getSaveFileName(this, tr("Save configurations"), {}, tr("CSV (*.csv)"));
            QString error;
            if (!path.isEmpty() && !doc::writeConfigurations(rows(), path, error)) {
                message->setText(error);
            }
        });
        grid = new QTableWidget;
        grid->setSelectionMode(QAbstractItemView::SingleSelection);
        grid->setSelectionBehavior(QAbstractItemView::SelectRows);
        grid->horizontalHeader()->setDefaultSectionSize(160);
        layout->addWidget(grid);
        fill(model.configurations);
        message = new QLabel(model.configurationError);
        message->setWordWrap(true);
        layout->addWidget(message);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            if (validate()) {
                accept();
            }
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    }

    Rows rows() const {
        Rows result;
        for (int i = 0; i < grid->rowCount(); ++i) {
            auto& row = result.emplace_back();
            row.name = grid->item(i, 0)->text();
            for (int j = 1; j < grid->columnCount(); ++j) {
                const auto* item = grid->item(i, j);
                if (item && !item->text().isEmpty()) {
                    row.cells.insert(grid->horizontalHeaderItem(j)->text(), item->text());
                }
            }
        }
        return result;
    }

    QString active() const { return grid->item(std::max(0, grid->currentRow()), 0)->text(); }

private:
    bool validate() {
        const QString error = doc::validateConfigurations(m_model, rows());
        message->setText(error);
        return error.isEmpty();
    }

    int column(const QString& key) {
        const int n = grid->columnCount();
        for (int j = 1; j < n; ++j) {
            if (grid->horizontalHeaderItem(j)->text() == key) {
                return j;
            }
        }
        grid->insertColumn(n);
        grid->setHorizontalHeaderItem(n, new QTableWidgetItem(key));
        return n;
    }

    void fill(const Rows& rows) {
        grid->setRowCount(0);
        grid->setColumnCount(1);
        grid->setHorizontalHeaderLabels({tr("Configuration")});
        int selected = 0;
        for (const auto& row : rows) {
            const int i = grid->rowCount();
            if (row.name == m_model.activeConfiguration) {
                selected = i;
            }
            grid->insertRow(i);
            grid->setItem(i, 0, new QTableWidgetItem(row.name));
            for (auto it = row.cells.cbegin(); it != row.cells.cend(); ++it) {
                grid->setItem(i, column(it.key()), new QTableWidgetItem(it.value()));
            }
        }
        grid->setCurrentCell(selected, 0);
    }

    const doc::PartModel& m_model;
    QTableWidget* grid;
    QLabel* message;
};

} // namespace

void editConfigurations(doc::Document& document, QWidget* parent) {
    Table dialog(document.model(), parent);
    if (dialog.exec() == QDialog::Accepted) {
        document.transact(dialog.windowTitle(), [&](doc::PartModel& m) {
            m.configurations = dialog.rows();
            m.activeConfiguration = dialog.active();
            return true;
        });
    }
}

} // namespace bl::ui
