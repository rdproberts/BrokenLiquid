#include "ui/board/FinishDialogs.h"

#include "board/FinishedBoard.h"
#include "board/FitCheck.h"
#include "board/SolidBoard.h"
#include "board/Taken.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>

namespace bl::ui {
namespace {

void countBoards(const assembly::AssemblyModel& model, qsizetype& count, qsizetype& tracks) {
    for (const auto& c : model.components) {
        if (c.suppressed || c.hidden || !c.part)
            continue;
        if (c.assembly) {
            countBoards(*c.assembly, count, tracks);
        } else if (const auto* design = board::designOf(*c.part)) {
            ++count;
            tracks += design->layout.tracks.size();
        }
    }
}

void lengthBox(QDoubleSpinBox& box) {
    box.setRange(0, 1000);
    box.setDecimals(4);
    box.setSingleStep(0.1);
    box.setSuffix(QObject::tr(" mm"));
}

class FinishDialog : public QDialog {
public:
    FinishDialog(QWidget* parent, qsizetype boards, qsizetype tracks, bool step) : QDialog(parent) {
        setWindowTitle(tr("Export Board (Preview)"));
        auto* layout = new QFormLayout(this);
        layout->addRow(new QLabel(tr("Boards: %1    Tracks: %2").arg(boards).arg(tracks)));
        parts.setText(tr("Include components"));
        parts.setChecked(true);
        lengthBox(minimum);
        connect(&parts, &QCheckBox::toggled, &minimum, &QWidget::setEnabled);
        layout->addRow(&parts);
        layout->addRow(tr("Minimum height"), &minimum);
        plated.setText(tr("Colour plated holes"));
        plated.setChecked(true);
        if (step)
            layout->addRow(&plated);
        copper.setText(tr("Solid copper by net and layer"));
        layout->addRow(&copper);
        auto* note = new QLabel(step ? tr("Copper makes the file large and slow to write. In a trial, a board with "
                                          "2,000 tracks took 7 seconds and 36 MB, one with 20,000 tracks over a "
                                          "minute and 390 MB.")
                                     : tr("Copper is a few hundredths of a millimetre thick. Leave it out for a print."));
        note->setWordWrap(true);
        note->setMinimumWidth(325);
        note->setVisible(false);
        layout->addRow(note);
        connect(&copper, &QCheckBox::toggled, note, &QWidget::setVisible);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Export"));
        layout->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    }
    board::FinishOptions options() const {
        return {parts.isChecked(), copper.isChecked(), plated.isChecked(), minimum.value()};
    }

private:
    QCheckBox parts, copper, plated;
    QDoubleSpinBox minimum;
};

class CheckDialog : public QDialog {
public:
    CheckDialog(QWidget* parent, board::BoardDocument& doc) : QDialog(parent), document(doc) {
        setWindowTitle(tr("3D Check (Preview)"));
        auto* layout = new QFormLayout(this);
        lengthBox(clearance);
        layout->addRow(tr("Clearance"), &clearance);
        auto* browse = new QPushButton(tr("Housing…"));
        housing.setPlaceholderText(tr("Optional part or STEP in board coordinates"));
        housing.setClearButtonEnabled(true);
        layout->addRow(browse, &housing);
        layout->addRow(&summary);
        layout->addRow(&list);
        list.setWordWrap(true);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        auto* check = buttons->addButton(tr("Check"), QDialogButtonBox::ActionRole);
        change = buttons->addButton(tr("Ignore Pair…"), QDialogButtonBox::ActionRole);
        check->setDefault(true);
        layout->addRow(buttons);
        resize(540, 340);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(check, &QPushButton::clicked, this, [this] { run(); });
        connect(browse, &QPushButton::clicked, this, [this] {
            auto file = QFileDialog::getOpenFileName(this, tr("Choose Housing"), {},
                                                     tr("3D files (*.blpart *.step *.stp)"));
            if (!file.isEmpty())
                housing.setText(file);
        });
        const auto stale = [this] {
            list.clear();
            change->setEnabled(false);
            summary.setText(tr("Press Check to use these settings."));
        };
        connect(&housing, &QLineEdit::textChanged, this, stale);
        connect(&clearance, &QDoubleSpinBox::valueChanged, this, stale);
        connect(&list, &QListWidget::currentRowChanged, this, [this](int row) {
            change->setEnabled(row >= 0 && !issues[row].first.isNull() && !issues[row].second.isNull());
            change->setText(row >= 0 && !issues[row].reason.isEmpty() ? tr("Restore Pair")
                                                                      : tr("Ignore Pair…"));
        });
        connect(change, &QPushButton::clicked, this, [this] {
            const auto hit = issues.at(list.currentRow());
            try {
                if (!hit.reason.isEmpty()) {
                    board::restoreFit(document, hit.first, hit.second);
                } else {
                    bool ok = false;
                    const auto reason =
                        QInputDialog::getText(this, tr("Ignore Pair"), tr("Why can these parts overlap?"),
                                              QLineEdit::Normal, {}, &ok);
                    if (!ok)
                        return;
                    board::allowFit(document, hit.first, hit.second, reason);
                }
                run();
            } catch (const std::exception& e) {
                QMessageBox::warning(this, windowTitle(), QString::fromUtf8(e.what()));
            }
        });
        run();
    }

private:
    void run() {
        list.clear();
        change->setEnabled(false);
        QProgressDialog progress(tr("Comparing parts…"), tr("Cancel"), 0, 0, this);
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(700);
        try {
            issues = board::checkFit(document, clearance.value(), housing.text().trimmed(), [&](int done, int total) {
                progress.setMaximum(total);
                progress.setValue(done);
                return !progress.wasCanceled();
            });
        } catch (const std::exception& e) {
            const bool stopped = progress.wasCanceled();
            progress.reset();
            summary.setText(tr("The check did not finish."));
            if (!stopped)
                QMessageBox::warning(this, windowTitle(), QString::fromUtf8(e.what()));
            return;
        }
        progress.reset();
        int found = 0;
        const auto& design = document.design();
        auto other = design.fits;
        for (const auto& hit : std::as_const(issues)) {
            if (hit.reason.isEmpty()) {
                ++found;
                list.addItem(hit.text);
            } else {
                list.addItem(tr("%1 Ignored: %2").arg(hit.text, hit.reason));
                other.remove(std::minmax(hit.first, hit.second));
            }
        }
        const auto name = [&](QUuid id) {
            const auto* p = design.layout.placements.find(id);
            return p ? board::takenOf(design, *p).reference : tr("Removed part");
        };
        for (const auto& [pair, reason] : other.asKeyValueRange()) {
            issues.append(board::FitIssue{pair.first, pair.second, {}, reason, 0, {}});
            list.addItem(tr("%1 and %2. Ignored: %3").arg(name(pair.first), name(pair.second), reason));
        }
        summary.setText(tr("Problems: %1    Ignored pairs: %2").arg(found).arg(design.fits.size()));
        if (list.count())
            list.setCurrentRow(0);
    }

    board::BoardDocument& document;
    QDoubleSpinBox clearance;
    QLineEdit housing;
    QListWidget list;
    QLabel summary;
    QPushButton* change;
    QList<board::FitIssue> issues;
};

} // namespace

void showFitCheck(QWidget* parent, board::BoardDocument& board) {
    CheckDialog(parent, board).exec();
}

bool prepareFinishedExport(QWidget* parent, const board::BoardDocument* doc,
                           const assembly::AssemblyModel* model, kernel::ExportFormat format, bool exploded,
                           assembly::AssemblyExport& out) {
    const bool mesh = kernel::isMeshFormat(format);
    qsizetype count = doc ? 1 : 0, tracks = doc ? doc->design().layout.tracks.size() : 0;
    if (model)
        countBoards(*model, count, tracks);
    if (!count) {
        out = assembly::exportOf(*model, mesh, exploded);
        return true;
    }
    FinishDialog dialog(parent, count, tracks, format == kernel::ExportFormat::Step);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    QApplication::setOverrideCursor(Qt::BusyCursor);
    try {
        out = doc ? board::finishedBoard(doc->design(), mesh, dialog.options())
                  : board::finishedAssembly(*model, mesh, exploded, dialog.options());
    } catch (const std::exception& e) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(parent, QObject::tr("Export Board"), QString::fromUtf8(e.what()));
        return false;
    }
    QApplication::restoreOverrideCursor();
    return true;
}

} // namespace bl::ui
