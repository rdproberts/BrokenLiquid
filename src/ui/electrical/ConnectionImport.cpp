#include "ui/electrical/ConnectionGrid.h"

#include "core/Paths.h"
#include "electrical/ConnectionTable.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bl::ui {

void importConnections(electrical::WiringDocument& document, const QByteArray& bytes, QWidget* parent) {
    namespace tab = electrical::table;
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Import connections"));
    dialog.resize(920, 540);
    auto* layout = new QVBoxLayout(&dialog);
    tab::Sheet sheet;
    try {
        sheet = tab::read(bytes);
    } catch (const std::exception& e) {
        QMessageBox::warning(parent, dialog.windowTitle(), QString::fromUtf8(e.what()));
        return;
    }
    QSettings layouts(QString::fromStdWString((paths::configDir() / "connection-columns.ini").wstring()),
                      QSettings::IniFormat);
    const auto signature = sheet.header ? sheet.titles.join(QChar(0)).toCaseFolded()
                                        : QStringLiteral("columns-%1").arg(sheet.titles.size());
    layouts.beginGroup(QString::fromLatin1(QCryptographicHash::hash(signature.toUtf8(), QCryptographicHash::Sha256).toHex()));
    auto* headings = new QCheckBox(QObject::tr("First row contains headings"));
    headings->setChecked(layouts.value("headings", sheet.header).toBool());
    layout->addWidget(headings);
    layout->addWidget(new QLabel(QObject::tr("Choose the field above each column. Up to 30 source rows are shown.")));
    auto* sample = new QTableWidget(int(std::min<qsizetype>(30, sheet.rows.size())) + 1,
                                    int(sheet.titles.size()));
    sample->setEditTriggers(QAbstractItemView::NoEditTriggers);
    sample->horizontalHeader()->setDefaultSectionSize(136);
    sample->horizontalHeader()->hide();
    sample->verticalHeader()->hide();
    layout->addWidget(sample, 2);
    for (int r = 1; r < sample->rowCount(); ++r) {
        for (int c = 0; c < sample->columnCount(); ++c)
            sample->setItem(r, c, new QTableWidgetItem(sheet.rows[r - 1].value(c)));
    }
    auto* result = new QPlainTextEdit;
    result->setReadOnly(true);
    layout->addWidget(result, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    auto* apply = buttons->button(QDialogButtonBox::Ok);
    apply->setText(QObject::tr("Import"));
    tab::Preview preview;
    const auto update = [&] {
        apply->setEnabled(false);
        sheet.header = headings->isChecked();
        try {
            preview = tab::preview(document.project(), sheet.mapped());
            if (!preview.issues.empty()) {
                QStringList errors;
                for (const auto& e : std::as_const(preview.issues)) {
                    errors << QObject::tr("Row %1, %2 — %3").arg(e.row + sheet.above + (sheet.header ? 2 : 1))
                                  .arg(tab::headings()[e.field], e.reason);
                    if (errors.size() == 100) break;
                }
                result->setPlainText(errors.join('\n'));
                return;
            }
            const auto summary = [](const QString& title, const QStringList& rows) {
                return QObject::tr("%1 (%2)   %3").arg(title).arg(rows.size()).arg(rows.join(", "));
            };
            result->setPlainText(QStringList{summary(QObject::tr("Add"), preview.added),
                                             summary(QObject::tr("Change"), preview.changed),
                                             summary(QObject::tr("Leave alone"), preview.same),
                                             summary(QObject::tr("New devices"), preview.devices),
                                             summary(QObject::tr("New pins on known devices"), preview.pins)}.join('\n'));
            apply->setEnabled(true);
        } catch (const std::exception& e) {
            result->setPlainText(QString::fromUtf8(e.what()));
        }
    };
    for (int i = 0; i < sample->columnCount(); ++i) {
        auto* box = new QComboBox;
        box->addItem(QObject::tr("Skip"));
        box->addItems(tab::headings());
        box->setCurrentIndex(layouts.value(QString::number(i), sheet.mapping[i]).toInt() + 1);
        sheet.mapping[i] = box->currentIndex() - 1;
        sample->setCellWidget(0, i, box);
        QObject::connect(box, &QComboBox::currentIndexChanged, &dialog, [&, i](int field) {
            sheet.mapping[i] = field - 1;
            update();
        });
    }
    QObject::connect(headings, &QCheckBox::toggled, &dialog, update);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    const auto revision = document.revision();
    if (!dialog.exec()) return;
    if (revision != document.revision()) {
        QMessageBox::warning(parent, dialog.windowTitle(), QObject::tr("The project changed. Preview the rows again."));
        return;
    }
    if (preview.different()) {
        document.transact(QObject::tr("Import connections"), [&](electrical::Project& p) {
            p = std::move(preview.project);
            return true;
        });
    }
    layouts.setValue("headings", sheet.header);
    for (int i = 0; i < sheet.mapping.size(); ++i) layouts.setValue(QString::number(i), sheet.mapping[i]);
}

} // namespace bl::ui
