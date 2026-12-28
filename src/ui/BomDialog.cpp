#include "ui/BomDialog.h"

#include "assembly/AssemblyDocument.h"

#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

BomDialog::BomDialog(assembly::AssemblyDocument& document, const QString& folder, QWidget* parent)
    : QDialog(parent), m_document(document), m_supplies(new QComboBox(this)), m_name(document.title()),
      m_units(document.units()), m_folder(folder), m_table(new QTableWidget(this)), m_total(new QLabel(this)) {
    const auto& model = document.model();
    setWindowTitle(tr("Bill of Materials — %1").arg(m_name));
    resize(760, 420);
    auto* layout = new QVBoxLayout(this);

    const bool nested = std::any_of(model.components.begin(), model.components.end(),
                                    [](const assembly::Component& c) { return c.assembly && !c.suppressed; });
    if (nested) {
        auto* kind = new QComboBox(this);
        kind->addItem(tr("Sub-assemblies as one item"), static_cast<int>(assembly::BomKind::TopLevel));
        kind->addItem(tr("Parts only"), static_cast<int>(assembly::BomKind::PartsOnly));
        connect(kind, &QComboBox::currentIndexChanged, this, [this, kind] {
            m_kind = static_cast<assembly::BomKind>(kind->currentData().toInt());
            fill();
        });
        auto* row = new QHBoxLayout;
        row->addWidget(new QLabel(tr("List:"), this));
        row->addWidget(kind);
        row->addStretch();
        layout->addLayout(row);
    }

    const QStringList headers{tr("Item"),     tr("Part Number"), tr("Description"), tr("Material"),
                              tr("Quantity"), tr("Mass"), tr("Total"), tr("Cut lengths"), tr("Note")};
    m_table->setColumnCount(static_cast<int>(headers.size()));
    m_table->setHorizontalHeaderLabels(headers);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->hide();
    layout->addWidget(m_table);
    layout->addWidget(m_total);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("Items without a file"), this));
    m_supplies->setAccessibleName(tr("Items without a file"));
    row->addWidget(m_supplies, 1);
    auto* add = new QPushButton(tr("Add…"), this);
    auto* edit = new QPushButton(tr("Edit…"), this);
    auto* remove = new QPushButton(tr("Remove"), this);
    row->addWidget(add);
    row->addWidget(edit);
    row->addWidget(remove);
    layout->addLayout(row);
    connect(add, &QPushButton::clicked, this, [this] { editSupply(true); });
    connect(edit, &QPushButton::clicked, this, [this] { editSupply(false); });
    connect(remove, &QPushButton::clicked, this, &BomDialog::removeSupply);
    connect(m_supplies, &QComboBox::currentIndexChanged, this, [edit, remove](int i) {
        edit->setEnabled(i >= 0);
        remove->setEnabled(i >= 0);
    });
    edit->setEnabled(false);
    remove->setEnabled(false);
    fill();
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);

    auto* hint = new QLabel(tr("Part Number and Description come from the parts' custom properties, the mass from their "
                               "material. A part with the property BOM Length is listed by length: write a length such as "
                               "250 mm, or 'cut list' for the stock of a weldment."), this);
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

void BomDialog::fill() {
    const auto& model = m_document.model();
    const int current = m_supplies->currentIndex();
    m_supplies->clear();
    for (const auto& s : model.supplies) {
        const auto* count = std::get_if<int>(&s.amount);
        const auto text = count ? tr("%n piece(s)", nullptr, *count)
                                : QString::fromStdString(units::formatLength(std::get<double>(s.amount), m_units));
        m_supplies->addItem(tr("%1 — %2 %3").arg(s.name, text, s.partNumber), s.id);
    }
    if (current >= 0 && current < m_supplies->count()) {
        m_supplies->setCurrentIndex(current);
    }
    m_items = assembly::billOfMaterials(model, m_kind);
    m_table->setRowCount(static_cast<int>(m_items.size()));
    const bool lengths = std::ranges::any_of(m_items, &assembly::BomItem::byLength);
    m_table->setColumnHidden(7, !lengths);
    m_table->setColumnHidden(8, std::ranges::none_of(m_items, [](const auto& i) { return !i.note.isEmpty(); }));
    qint64 pieces = 0;
    double mass = 0.0;
    bool weighed = true;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const assembly::BomItem& item = m_items[static_cast<size_t>(row)];
        const auto massText = [this](double grams) {
            return grams > 0.0 ? QString::fromStdString(units::formatMass(grams, m_units)) : QStringLiteral("–");
        };
        const QStringList cells{QString::number(item.number), item.partNumber, item.description,
                                item.material, item.quantityText(m_units), massText(item.mass),
                                massText(item.mass * static_cast<double>(item.quantity)), item.cutText(m_units), item.note};
        for (int column = 0; column < cells.size(); ++column) {
            auto* cell = new QTableWidgetItem(cells[column]);
            const bool number = column == 0 || column >= 4;
            cell->setTextAlignment((number ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
            cell->setToolTip(column >= 7 ? cells[column] : QDir::toNativeSeparators(item.file));
            m_table->setItem(row, column, cell);
        }
        pieces += item.quantity;
        mass += item.mass * static_cast<double>(item.quantity);
        weighed = weighed && item.mass > 0.0;
    }
    m_table->resizeColumnsToContents();
    QString total = lengths ? tr("%1 piece(s) and %2 length item(s)").arg(pieces).arg(
                                  std::ranges::count_if(m_items, &assembly::BomItem::byLength))
                            : tr("%1 part(s) in %2 item(s)").arg(pieces).arg(m_items.size());
    if (mass > 0.0) {
        total += tr(", %1").arg(QString::fromStdString(units::formatMass(mass, m_units)));
        if (!weighed) {
            total += lengths || !model.supplies.empty() ? tr(" for items with a known mass")
                                                        : tr(" without the parts that have no material");
        }
    }
    m_total->setText(total);
}

void BomDialog::editSupply(bool add) {
    const int index = m_supplies->currentIndex();
    if (!add && index < 0) {
        return;
    }
    assembly::BomSupply item = add ? assembly::BomSupply{} : m_document.model().supplies.at(index);
    QDialog box(this);
    box.setWindowTitle(add ? tr("Add Item") : tr("Edit Item"));
    QFormLayout fields(&box);
    QLineEdit name(item.name), number(item.partNumber), note(item.note), amount;
    QComboBox unit;
    unit.addItems({tr("Pieces"), tr("Length (%1)").arg(QLatin1String(units::lengthSymbol(m_units.system)))});
    if (const auto* count = std::get_if<int>(&item.amount)) {
        amount.setText(QString::number(*count));
    } else {
        unit.setCurrentIndex(1);
        amount.setText(QString::number(std::get<double>(item.amount) / units::lengthFactor(m_units.system), 'g', 16));
    }
    fields.addRow(tr("&Name"), &name);
    fields.addRow(tr("Part n&umber"), &number);
    fields.addRow(tr("Count &by"), &unit);
    fields.addRow(tr("&Quantity"), &amount);
    fields.addRow(tr("N&ote"), &note);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    fields.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::rejected, &box, &QDialog::reject);
    connect(&buttons, &QDialogButtonBox::accepted, &box, [&] {
        item.name = name.text().trimmed();
        item.partNumber = number.text().trimmed();
        item.note = note.text().trimmed();
        if (unit.currentIndex() == 0) {
            item.amount = amount.text().toInt();
        } else {
            item.amount = units::parseLength(amount.text().toStdString(), m_units).value_or(0.0);
        }
        if (const auto why = assembly::supplyError(item); !why.isEmpty()) {
            QMessageBox::warning(&box, box.windowTitle(), why);
            return;
        }
        box.accept();
    });
    if (box.exec() != QDialog::Accepted) {
        return;
    }
    m_document.transact(box.windowTitle(), [&](assembly::AssemblyModel& m) {
        if (add) {
            m.supplies.push_back(item);
        } else {
            m.supplies.at(index) = item;
        }
        return true;
    });
    fill();
    m_supplies->setCurrentIndex(m_supplies->findData(item.id));
}

void BomDialog::removeSupply() {
    const QUuid id = m_supplies->currentData().toUuid();
    m_document.transact(tr("Remove Item"), [&](assembly::AssemblyModel& m) {
        return std::erase_if(m.supplies, [id](const auto& s) { return s.id == id; }) > 0;
    });
    fill();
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
        if (!m_table->isColumnHidden(column)) {
            header << m_table->horizontalHeaderItem(column)->text();
        }
    }
    lines << header.join(QLatin1Char('\t'));
    for (int row = 0; row < m_table->rowCount(); ++row) {
        QStringList cells;
        for (int column = 0; column < m_table->columnCount(); ++column) {
            if (!m_table->isColumnHidden(column)) {
                cells << m_table->item(row, column)->text();
            }
        }
        lines << cells.join(QLatin1Char('\t'));
    }
    QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

} // namespace bl::ui
