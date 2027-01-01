#include "board/Library.h"
#include "ui/board/PartPicture.h"
#include "ui/electrical/SymbolEditor.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <spdlog/spdlog.h>

namespace bl::ui {

void SymbolEditor::makeComponent(const QString& demo) {
    const bool trial = !demo.isEmpty();
    metadata();
    const auto& symbol = model.value;
    const auto warn = [&](const QString& message) {
        if (trial)
            spdlog::error("demo symbol-component: {}", message.toStdString());
        else
            QMessageBox::warning(this, tr("Make a component"), message);
    };
    if (const auto issues = faultsOf(symbol); !issues.empty())
        return warn(issues.join('\n'));
    try {
        const auto packages = board::starterPackages();
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Make a component"));
        QFormLayout form(&dialog);
        QComboBox choices;
        int pins = 0;
        for (const auto& unit : symbol.units)
            pins += int(unit.pins.size());
        for (const auto& package : packages) {
            if (package.pins - package.without.size() == pins &&
                board::faultsOf(withPackage(symbol, package)).empty())
                choices.addItem(package.name);
        }
        if (!choices.count())
            return warn(tr("No starter package matches these pin numbers. Check the numbers or save the "
                           "symbol on its own."));
        // Two parts with the same pin count can be quite different mechanically.
        choices.setPlaceholderText(tr("Choose a package"));
        choices.setCurrentIndex(-1);
        form.addRow(tr("Package for %1").arg(symbol.name), &choices);
        QLabel size;
        form.addRow(&size);
        PartPictures preview(&dialog);
        preview.symbol = std::make_shared<const electrical::Symbol>(symbol);
        form.addRow(&preview);
        QLineEdit sheet;
        form.addRow(tr("Data sheet (optional)"), &sheet);
        form.addRow(new QLabel(tr("Check dimensions and pin 1. Each pin goes to the pad with its number.")));
        QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
        form.addRow(&buttons);
        auto* saveButton = buttons.button(QDialogButtonBox::Save);
        saveButton->setEnabled(false);
        connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        board::WholePart whole;
        const auto show = [&] {
            const auto key = choices.currentText();
            const auto package = packages.value(key);
            whole = withPackage(symbol, package);
            size.setText(whole.footprints.value(key)->description);
            saveButton->setEnabled(true);
            preview.footprint = whole.footprints.value(key);
            preview.body = bodyPicture(whole, key, 200);
            preview.update();
        };
        connect(&choices, &QComboBox::currentTextChanged, &dialog, show);
        if (trial) {
            QTimer::singleShot(0, &dialog, [&] {
                choices.setCurrentText("SOIC-8");
                sheet.setText("https://www.ti.com/lit/ds/symlink/tl072.pdf");
                if (demo.endsWith(QLatin1String("-choose")))
                    return;
                if (saveButton->isEnabled())
                    saveButton->click();
                else
                    dialog.reject();
            });
        }
        if (dialog.exec() != QDialog::Accepted || whole.part.footprints.isEmpty())
            return;
        whole.part.dataSheet = sheet.text().trimmed();
        if (trial) {
            QTemporaryDir folder;
            if (!folder.isValid())
                return warn(tr("Cannot make a temporary library."));
            board::makeLibrary(folder.path(), "Trial");
            board::savePart(folder.path(), whole);
            const auto read = board::Library::read(folder.path());
            const auto item = read->find(symbol.name);
            if (!item || choices.currentText() != "SOIC-8" || !board::faultsOf(read->whole(*item)).empty())
                return warn(tr("Check the saved component."));
            spdlog::info("demo symbol-component: {} pins, SOIC-8 saved and reopened", pins);
        } else {
            auto& all = board::Libraries::global();
            const auto folder = all.ownFolder();
            if (QFileInfo::exists(board::symbolFile(folder, symbol.name)) ||
                (QFileInfo::exists(folder) && board::Library::read(folder)->find(symbol.name)))
                return warn(
                    tr("That name is already in your library. Give the new component a different name."));
            library = all.save(whole);
            savedName = symbol.name;
        }
        saved = fileOf(symbol);
        hint->setText(
            tr("Saved %1 with %2. Find it in Place Component.").arg(symbol.name, choices.currentText()));
    } catch (const std::exception& e) {
        warn(QString::fromUtf8(e.what()));
    }
}

} // namespace bl::ui
