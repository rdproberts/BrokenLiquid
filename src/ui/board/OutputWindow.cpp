// Pages of a circuit as files and on a printer, from the main window.

#include "board/BoardDocument.h"
#include "board/PageEdit.h"
#include "core/Settings.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PrintSheets.h"
#include "ui/board/BoardPage.h"
#include "ui/board/PagesDialog.h"
#include "ui/board/SchematicView.h"

#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QPrintDialog>
#include <QPrinter>
#include <QProgressDialog>
#include <QTimer>
#include <QtConcurrentRun>

#include <atomic>

namespace bl::ui {

namespace {

struct Written {
    QStringList files;
    QString error;
    bool stopped = false;
};

// Writes them in the background. The window stays alive, but takes nothing until it is done or somebody stops it.
Written writePages(QWidget* parent, drawing::SheetSet sheets, const QString& path) {
    std::atomic_int done = 0;
    std::atomic_bool stop = false;
    const int count = static_cast<int>(sheets.names.size());
    sheets.done = [&](int number) {
        done = number;
        return !stop;
    };
    QFutureWatcher<Written> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcher<Written>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&sheets, path] {
        Written out;
        out.files = drawing::exportSheets(sheets, path, &out.error);
        return out;
    }));
    QTimer::singleShot(300, &loop, &QEventLoop::quit); // a few pages are done before a progress bar could be read
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (!watcher.isFinished()) {
        QProgressDialog progress(MainWindow::tr("Writing %1 pages…").arg(count), MainWindow::tr("Cancel"), 0, count, parent);
        progress.setWindowTitle(MainWindow::tr("Export"));
        progress.setWindowModality(Qt::WindowModal);
        progress.setAutoReset(false);
        progress.setAutoClose(false);
        progress.setMinimumDuration(0);
        QObject::connect(&progress, &QProgressDialog::canceled, &progress, [&] { stop = true; });
        QTimer tick;
        QObject::connect(&tick, &QTimer::timeout, &progress, [&] {
            if (!stop) {
                progress.setValue(done);
            }
        });
        tick.start(50);
        progress.show();
        if (!watcher.isFinished()) {
            loop.exec();
        }
    }
    watcher.waitForFinished();
    Written out = watcher.result();
    out.stopped = stop && done < count;
    return out;
}

} // namespace

void MainWindow::exportPages() {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    if (m_exportsBusy > 0) {
        showStatus(tr("Still busy with the previous file…"), 3000);
        return;
    }
    finishCommand(false);
    PagesDialog dialog(d->design(), d->title(), board::pageAt(d->circuit(), m_activeView->board()->schematic()->page()), PagesDialog::Purpose::Export, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    Settings& s = Settings::global();
    const QString format = dialog.format();
    const QHash<QString, QString> filters{{QStringLiteral("pdf"), tr("PDF (*.pdf)")}, {QStringLiteral("svg"), tr("SVG (*.svg)")},
                                          {QStringLiteral("dxf"), tr("DXF (*.dxf)")}, {QStringLiteral("png"), tr("PNG picture (*.png)")}};
    const QString dir = QString::fromStdString(s.get<std::string>("files.exportDir", s.get<std::string>("files.lastDir", "")));
    QString path = QFileDialog::getSaveFileName(this, tr("Export Pages"), QDir(dir).filePath(d->title() + QLatin1Char('.') + format), filters.value(format));
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().toLower() != format) {
        path += QLatin1Char('.') + format;
    }
    s.set("files.exportDir", QFileInfo(path).absolutePath().toStdString());
    writeBoardPages(dialog.sheets(), path);
}

void MainWindow::writeBoardPages(const drawing::SheetSet& sheets, const QString& path) {
    // The file dialog asked about the name that was typed. With a file for each page these are others.
    const QStringList files = drawing::filesFor(sheets.names, path);
    QStringList there;
    for (const QString& file : files) {
        if (file != path && QFileInfo::exists(file)) {
            there << QFileInfo(file).fileName();
        }
    }
    if (!there.isEmpty()) {
        const QString names = there.mid(0, 8).join(QLatin1Char('\n')) + (there.size() > 8 ? QStringLiteral("\n…") : QString());
        if (QMessageBox::question(this, tr("Export"), tr("%1 of these files are there already. Replace them?\n\n%2").arg(there.size()).arg(names)) != QMessageBox::Yes) {
            return;
        }
    }
    ++m_exportsBusy;
    const Written written = writePages(this, sheets, path);
    --m_exportsBusy;
    const QString folder = QDir::toNativeSeparators(QFileInfo(path).absolutePath());
    if (!written.error.isEmpty()) {
        QMessageBox::warning(this, tr("Export"), written.files.isEmpty() ? written.error
                                                                         : tr("%1\n\nWritten before that: %2 of %3 files.").arg(written.error).arg(written.files.size()).arg(files.size()));
    } else if (written.stopped) {
        showStatus(written.files.isEmpty() ? tr("Stopped. No file was written.")
                                           : tr("Stopped. %1 of %2 files are in %3.").arg(written.files.size()).arg(files.size()).arg(folder), 8000);
    } else {
        showStatus(written.files.size() == 1 ? tr("Exported %1.").arg(QDir::toNativeSeparators(written.files.front()))
                                             : tr("Exported %1 files, one for each page, to %2.").arg(written.files.size()).arg(folder), 8000);
    }
}

void MainWindow::printPages() {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    finishCommand(false);
    PagesDialog dialog(d->design(), d->title(), board::pageAt(d->circuit(), m_activeView->board()->schematic()->page()), PagesDialog::Purpose::Print, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const drawing::SheetSet sheets = dialog.sheets();
    const int count = static_cast<int>(sheets.names.size());
    QPrinter printer(QPrinter::HighResolution);
    printer.setDocName(d->title());
    printer.setPageLayout(layoutFor(sheets.sheet(0)));
    if (const auto paper = dialog.paper()) {
        const drawing::PaperSize& size = drawing::sizeOf(*paper);
        printer.setPageLayout(layoutFor({size.width, size.height, {}}));
    }
    QPrintDialog native(&printer, this);
    native.setWindowTitle(tr("Print Pages"));
    if (native.exec() != QDialog::Accepted) {
        return;
    }
    printer.setFullPage(true); // whatever the dialog made of it: pages bring their own margins
    const bool own = !dialog.paper(); // each page on its size
    QProgressDialog progress(tr("Printing %1 pages…").arg(count), tr("Cancel"), 0, count, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);
    const bool printed = printSheets(printer, count, [&](int i) {
        const drawing::Display sheet = sheets.sheet(i);
        if (own) {
            printer.setPageSize(layoutFor(sheet).pageSize());
        }
        return sheet;
    }, dialog.fitted(), sheets.color, [&](int done) {
        progress.setValue(done);
        return !progress.wasCanceled();
    });
    if (printed) {
        showStatus(count == 1 ? tr("Sent one page to %1.").arg(printer.printerName()) : tr("Sent %1 pages to %2.").arg(count).arg(printer.printerName()), 8000);
    } else if (progress.wasCanceled()) {
        showStatus(tr("Printing was called off."), 8000);
    } else {
        QMessageBox::warning(this, tr("Print"), tr("The printer could not be started."));
    }
}

} // namespace bl::ui
