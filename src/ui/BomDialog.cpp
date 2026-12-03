#include "ui/BomDialog.h"

#include <QClipboard>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bl::ui {

BomDialog::BomDialog(const QString& assemblyName, std::vector<assembly::BomItem> items, const Units& units,
                     const QString& folder, QWidget* parent)
    : QDialog(parent), m_name(assemblyName), m_items(std::move(items)), m_units(units), m_folder(folder),
      m_table(new QTableWidget(this)) {
    setWindowTitle(tr("Bill of Materials — %1").arg(assemblyName));
    resize(760, 420);
    auto* layout = new QVBoxLayout(this);

    const QStringList headers{tr("Item"),     tr("Part Number"), tr("Description"), tr("Material"),
                              tr("Quantity"), tr("Mass"),        tr("Total")};
    m_table->setColumnCount(static_cast<int>(headers.size()));
    m_table->setHorizontalHeaderLabels(headers);
    m_table->setRowCount(static_cast<int>(m_items.size()));
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->hide();
    int pieces = 0;
    double mass = 0.0;
    bool weighed = true;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const assembly::BomItem& item = m_items[static_cast<size_t>(row)];
        const auto massText = [&units](double grams) {
            return grams > 0.0 ? QString::fromStdString(units::formatMass(grams, units)) : QStringLiteral("–");
        };
        const QStringList cells{QString::number(item.number),   item.partNumber,    item.description,
                                item.material,                  QString::number(item.quantity),
                                massText(item.mass),            massText(item.mass * item.quantity)};
        for (int column = 0; column < cells.size(); ++column) {
            auto* cell = new QTableWidgetItem(cells[column]);
            const bool number = column == 0 || column >= 4;
            cell->setTextAlignment((number ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
            cell->setToolTip(QDir::toNativeSeparators(item.file));
            m_table->setItem(row, column, cell);
        }
        pieces += item.quantity;
        mass += item.mass * item.quantity;
        weighed = weighed && item.mass > 0.0;
    }
    m_table->resizeColumnsToContents();
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    layout->addWidget(m_table);

    QString total = tr("%1 part(s) in %2 item(s)").arg(pieces).arg(m_items.size());
    if (mass > 0.0) {
        total += tr(", %1").arg(QString::fromStdString(units::formatMass(mass, units)));
        if (!weighed) {
            total += tr(" without the parts that have no material");
        }
    }
    layout->addWidget(new QLabel(total, this));
    auto* hint = new QLabel(tr("Part Number and Description come from the parts' custom properties, the mass from their material."), this);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("PaneHint"));
    layout->addWidget(hint);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto* csv = buttons->addButton(tr("Save as CSV…"), QDialogButtonBox::ActionRole);
    auto* clipboard = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
    connect(csv, &QPushButton::clicked, this, &BomDialog::saveCsv);
    connect(clipboard, &QPushButton::clicked, this, &BomDialog::copy);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void BomDialog::saveCsv() {
    QString path = QFileDialog::getSaveFileName(this, tr("Save as CSV"), QDir(m_folder).filePath(m_name + QStringLiteral(" BOM.csv")),
                                                tr("CSV table (*.csv)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".csv");
    }
    QSaveFile file(path);
    // With a byte order mark, spreadsheets read the text as UTF-8.
    const QByteArray text = QByteArray("\xEF\xBB\xBF") + assembly::bomCsv(m_items, m_units).toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit()) {
        QMessageBox::warning(this, tr("Save as CSV"), tr("%1 could not be written.").arg(QDir::toNativeSeparators(path)));
    }
}

void BomDialog::copy() {
    QStringList lines;
    QStringList header;
    for (int column = 0; column < m_table->columnCount(); ++column) {
        header << m_table->horizontalHeaderItem(column)->text();
    }
    lines << header.join(QLatin1Char('\t'));
    for (int row = 0; row < m_table->rowCount(); ++row) {
        QStringList cells;
        for (int column = 0; column < m_table->columnCount(); ++column) {
            cells << m_table->item(row, column)->text();
        }
        lines << cells.join(QLatin1Char('\t'));
    }
    QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

} // namespace bl::ui
