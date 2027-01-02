#include "assembly/AssemblyDocument.h"
#include "doc/Document.h"
#include "doc/PointFile.h"
#include "ui/board/PartPicker.h"
#include "ui/electrical/ConnectorTools.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>

namespace bl::ui {
namespace {

std::optional<PickedPart> pick(QWidget* parent, const QString& number = {}) {
    PartDialog d(electrical::SymbolStyle::Iec, parent);
    d.picker().electricalOnly();
    d.picker().setText(number);
    return d.exec() == QDialog::Accepted ? d.picker().picked() : std::nullopt;
}

void catalogue(QWidget* parent, const doc::ElectricalData& data, const QString& path) {
    auto& libs = board::Libraries::global();
    auto name = QInputDialog::getText(parent, QObject::tr("Save to My Library"), QObject::tr("Entry name"),
                                      QLineEdit::Normal, data.number)
                    .trimmed();
    if (name.isEmpty())
        return;
    board::WholePart entry;
    for (const auto& e : libs.entries()) {
        if (e.folder != libs.ownFolder() || !e.library)
            continue;
        if (auto p = e.library->find(name)) {
            if (QMessageBox::question(
                    parent, QObject::tr("Save to My Library"),
                    QObject::tr("Update the electrical data and part file of %1?").arg(name)) !=
                QMessageBox::Yes)
                return;
            entry = e.library->whole(*p);
        }
    }
    auto& item = entry.part;
    item.name = name;
    item.description = data.description;
    item.electrical = data.spec;
    if (item.numbers.empty())
        item.numbers.append(board::MakerNumber{});
    item.numbers.front() = {data.maker, data.number};
    const auto relative = QDir(libs.ownFolder()).relativeFilePath(path);
    item.partFile = relative.startsWith("../") ? path : relative;
    libs.save(entry);
}

QStringList entries(const QLineEdit& edit) {
    QStringList list;
    for (const auto& word : edit.text().split(',')) {
        const auto value = word.trimmed();
        if (!value.isEmpty() && !list.contains(value))
            list << value;
    }
    return list;
}

} // namespace

QString chooseConnector(QWidget* parent, const assembly::AssemblyDocument& assembly) {
    QString other;
    for (const auto& c : assembly.model().components) {
        if (!c.part || c.suppressed || c.part->electrical.spec.matingNumber.isEmpty())
            continue;
        if (std::ranges::none_of(assembly.model().mates, [&](const auto& m) {
                return !m.suppressed && !m.contacts.empty() &&
                       (m.refs[0].component == c.id || m.refs[1].component == c.id);
            }))
            other = c.part->electrical.spec.matingNumber;
    }
    const auto p = pick(parent, other);
    if (!p)
        return {};
    const auto* lib = board::Libraries::global().entry(p->key.library);
    const auto& path = p->whole.part.partFile;
    if (!lib || path.isEmpty()) {
        QMessageBox::information(parent, QObject::tr("Insert connector"),
                                 QObject::tr("Choose an entry with a mechanical part file."));
        return {};
    }
    return QDir(lib->folder).absoluteFilePath(path);
}

void editElectrical(QWidget* parent, doc::Document& part) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Electrical Data"));
    auto* form = new QFormLayout(&dialog);
    QPushButton load(QObject::tr("Choose from library…"));
    form->addRow(&load);
    QLineEdit maker, number, description, series, other, sizes, terminals, accessories;
    QComboBox kind, group;
    kind.addItem(QObject::tr("Unspecified"), QString());
    kind.addItem(QObject::tr("Plug"), "plug");
    kind.addItem(QObject::tr("Socket"), "socket");
    kind.addItem(QObject::tr("Terminal"), "terminal");
    kind.addItem(QObject::tr("Cable"), "cable");
    form->addRow(QObject::tr("Kind"), &kind);
    form->addRow(QObject::tr("Maker"), &maker);
    form->addRow(QObject::tr("Part number"), &number);
    form->addRow(QObject::tr("Description"), &description);
    form->addRow(QObject::tr("Series"), &series);
    form->addRow(QObject::tr("Mating part number"), &other);
    form->addRow(QObject::tr("Wire sizes"), &sizes);
    QSpinBox perPin;
    perPin.setRange(0, 99);
    perPin.setSpecialValueText(QObject::tr("Not known"));
    perPin.setToolTip(QObject::tr("How many wires one terminal takes. The wiring check goes by it"));
    form->addRow(QObject::tr("Wires per pin"), &perPin);
    form->addRow(QObject::tr("Terminals"), &terminals);
    form->addRow(QObject::tr("Accessories"), &accessories);
    for (auto* line : {&sizes, &terminals, &accessories})
        line->setPlaceholderText(QObject::tr("Separate entries with commas"));
    const auto& model = part.model();
    auto fill = [&](const doc::ElectricalData& d) {
        kind.setCurrentIndex(std::max(0, kind.findData(d.spec.kind)));
        maker.setText(d.maker);
        number.setText(d.number);
        description.setText(d.description);
        series.setText(d.spec.series);
        other.setText(d.spec.matingNumber);
        sizes.setText(d.spec.wireSizes.join(", "));
        perPin.setValue(d.spec.wiresPerPin);
        terminals.setText(d.spec.terminals.join(", "));
        accessories.setText(d.spec.accessories.join(", "));
    };
    fill(model.electrical);
    QObject::connect(&load, &QPushButton::clicked, &dialog, [&] {
        const auto choice = pick(&dialog);
        if (!choice)
            return;
        const auto& p = choice->whole.part;
        const auto n = p.numbers.value(0);
        fill({p.electrical, n.maker, n.number, p.description});
    });
    QTableWidget table(0, 3);
    table.setHorizontalHeaderLabels({QObject::tr("Number"), QObject::tr("Name"), QObject::tr("Signal")});
    table.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table.setMinimumWidth(340);
    group.addItem(QObject::tr("Automatic (one group)"), QUuid());
    for (const auto& c : model.connections)
        if (c.kind == doc::ConnectionKind::Pins)
            group.addItem(model.feature(c.id)->name, c.id);
    group.setCurrentIndex(std::max(0, group.findData(model.electrical.point)));
    form->addRow(QObject::tr("Mating pins"), &group);
    form->addRow(&table);
    QUuid selected;
    bool edited = false;
    auto show = [&] {
        table.setRowCount(0);
        selected = group.currentData().toUuid();
        if (selected.isNull() && group.count() == 2)
            selected = group.itemData(1).toUuid();
        for (const auto& c : model.connections) {
            if (c.id != selected)
                continue;
            for (const auto& pin : c.pins) {
                const int row = table.rowCount();
                table.insertRow(row);
                int col = 0;
                for (const auto& label : {pin.number, pin.name, pin.signal})
                    table.setItem(row, col++, new QTableWidgetItem(label));
            }
        }
        table.setVisible(table.rowCount() > 0);
        edited = false;
    };
    show();
    QObject::connect(&group, &QComboBox::currentIndexChanged, &dialog, show);
    QObject::connect(&table, &QTableWidget::itemChanged, &dialog, [&] {
        edited = true;
        group.setEnabled(false);
    });
    QCheckBox beside(QObject::tr("Keep beside the source file"));
    beside.setEnabled(doc::pointSource(part.filePath()));
    beside.setChecked(doc::keptBeside(model.electrical, part.filePath()));
    form->addRow(&beside);
    QCheckBox save(QObject::tr("Also save catalogue entry to My Library…"));
    save.setEnabled(!part.filePath().isEmpty());
    form->addRow(&save);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        doc::ElectricalData data{{kind.currentData().toString(), series.text().trimmed(),
                                  other.text().trimmed(), entries(sizes), entries(terminals),
                                  entries(accessories), perPin.value()},
                                 maker.text().trimmed(),
                                 number.text().trimmed(),
                                 description.text().trimmed(),
                                 group.currentData().toUuid()};
        if (beside.isChecked())
            data.beside = part.filePath();
        if (edited && beside.isChecked() && !doc::isSeparate(*model.feature(selected), part.filePath())) {
            QMessageBox::warning(&dialog, dialog.windowTitle(),
                                 QObject::tr("These pins are in the part. Use a separate connection point to "
                                             "edit labels beside the file."));
            return;
        }
        if (!part.transact(dialog.windowTitle(),
                           [&](doc::PartModel& next) {
                               next.electrical = data;
                               if (edited) {
                                   auto& pins = next.feature(selected)->connection.pins;
                                   pins.clear();
                                   for (int r = 0; r < table.rowCount(); ++r) {
                                       auto cell = [&](int i) { return table.item(r, i)->text().trimmed(); };
                                       pins.push_back({cell(0), cell(1), cell(2)});
                                   }
                               }
                               return true;
                           }) &&
            !part.editError().isEmpty()) {
            QMessageBox::warning(&dialog, dialog.windowTitle(), part.editError());
            return;
        }
        dialog.accept();
    });
    if (dialog.exec() == QDialog::Accepted && save.isChecked()) {
        try {
            catalogue(parent, part.model().electrical, part.filePath());
        } catch (const std::exception& e) {
            QMessageBox::warning(parent, dialog.windowTitle(), QString::fromUtf8(e.what()));
        }
    }
}
} // namespace bl::ui
