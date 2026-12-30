#include "ui/electrical/SymbolEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTableWidget>

namespace bl::ui {

std::optional<electrical::Symbol> pastePins(QWidget* parent, const QString& name, const QString& prefix) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Symbol from a pin table"));
    dialog.resize(580, 560);
    auto* layout = new QFormLayout(&dialog);
    auto* text = new QPlainTextEdit;
    text->setPlaceholderText(QObject::tr("Paste pin number, name, kind and optional unit. Tabs, commas and ranges such as 1-8 work."));
    layout->addRow(text);
    auto* sample = new QTableWidget;
    sample->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addRow(sample);
    auto* heading = new QCheckBox(QObject::tr("First row gives column names"));
    layout->addRow(heading);
    QComboBox number, label, kind, unit;
    layout->addRow(QObject::tr("Pin number"), &number);
    layout->addRow(QObject::tr("Pin name"), &label);
    layout->addRow(QObject::tr("Electrical kind"), &kind);
    layout->addRow(QObject::tr("Unit"), &unit);
    auto* apart = new QCheckBox(QObject::tr("Supply pins in a piece of their own"));
    layout->addRow(apart);
    auto* status = new QLabel;
    status->setWordWrap(true);
    layout->addRow(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addRow(buttons);
    electrical::PinTable table;
    std::optional<electrical::Symbol> result;
    QObject::connect(text, &QPlainTextEdit::textChanged, [&] {
        try {
            table = electrical::pinTable(text->toPlainText());
            int count = 0;
            for (const auto& row : table.rows) count = std::max(count, int(row.size()));
            sample->clearContents();
            sample->setRowCount(std::min(30, int(table.rows.size())));
            sample->setColumnCount(count);
            for (int r = 0; r < sample->rowCount(); ++r) {
                for (int c = 0; c < count; ++c) sample->setItem(r, c, new QTableWidgetItem(table.rows[r].value(c)));
            }
            heading->setChecked(table.heading);
            const auto choices = [&](QComboBox& box, int guessed) {
                box.clear();
                box.addItem(QObject::tr("None"));
                for (int i = 0; i < count; ++i) box.addItem(QObject::tr("%1   %2").arg(i + 1).arg(table.rows.first().value(i)));
                box.setCurrentIndex(guessed + 1);
            };
            choices(number, table.number);
            choices(label, table.name);
            choices(kind, table.kind);
            choices(unit, table.unit);
            status->setText(QObject::tr("Read %1 rows. Up to 30 are shown.").arg(table.rows.size()));
        } catch (const std::exception& e) {
            table = {};
            status->setText(QString::fromUtf8(e.what()));
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, [&] {
        table.heading = heading->isChecked();
        table.number = number.currentIndex() - 1;
        table.name = label.currentIndex() - 1;
        table.kind = kind.currentIndex() - 1;
        table.unit = unit.currentIndex() - 1;
        table.supplyApart = apart->isChecked();
        try {
            result = electrical::fromPins(name, table, prefix);
            dialog.accept();
        } catch (const std::exception& e) {
            status->setText(QString::fromUtf8(e.what()));
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
    return result;
}

} // namespace bl::ui
