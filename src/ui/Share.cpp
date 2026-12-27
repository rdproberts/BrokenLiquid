#include "ui/Share.h"

#include "assembly/AssemblyDocument.h"
#include "doc/Document.h"
#include "drawing/Package.h"
#include "exchange/Share.h"
#include "ui/DocumentView.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {

void shareForBrowser(DocumentView* view, QString path) {
    if (!view || (!view->document() && !view->assembly())) {
        return;
    }
    const auto title = QObject::tr("Share for the Browser");
    const bool demo = !path.isEmpty();
    if (!demo) {
        path = QFileDialog::getSaveFileName(view, title, {}, QObject::tr("BrokenLiquid view (*.blview)"));
        if (path.isEmpty()) {
            return;
        }
        if (QFileInfo(path).suffix().isEmpty()) {
            path += QStringLiteral(".blview");
        }
    }
    const auto error = view->document() ? exchange::share(view->document()->model(), path)
                                        : exchange::share(view->assembly()->model(), path);
    if (demo) {
        spdlog::info("demo part-share: {} bytes, {}", QFileInfo(path).size(),
                     error.isEmpty() ? "saved" : error.toStdString());
    } else if (!error.isEmpty()) {
        QMessageBox::warning(view, title, error);
    }
}

void packageFiles(DocumentView* view) {
    const doc::DocumentBase* d = view ? view->base() : nullptr;
    if (!d || d->filePath().isEmpty()) {
        return;
    }
    const auto title = QObject::tr("Save Copy with All Files");
    const auto zip = QObject::tr("One file (*.zip)"), folder = QObject::tr("A new folder (*)");
    auto chosen = zip;
    const QFileInfo own(d->filePath());
    auto path = QFileDialog::getSaveFileName(view, title, own.dir().filePath(own.completeBaseName() + QStringLiteral(".zip")),
                                             zip + QStringLiteral(";;") + folder, &chosen);
    if (path.isEmpty()) {
        return;
    }
    const bool packed = path.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive);
    if (chosen == folder && packed) {
        path.chop(4);
    } else if (chosen == zip && !packed) {
        path += QStringLiteral(".zip");
    }
    QString error;
    const auto files = drawing::usedFiles(*d);
    const auto made = drawing::package(*d, path, &error);
    if (made.isEmpty()) {
        QMessageBox::warning(view, title, error);
        return;
    }
    const auto outside = std::ranges::count_if(files, &drawing::UsedFile::outside);
    auto text = QObject::tr("%1 has %2 and the %n file(s) it uses.", nullptr, static_cast<int>(files.size()))
                    .arg(QDir::toNativeSeparators(path), own.fileName());
    if (outside > 0) {
        text += QStringLiteral("\n\n") + QObject::tr("%n of them came from other folders and are in \"Other Files\".", nullptr, static_cast<int>(outside));
    }
    QMessageBox::information(view, title, text);
}

} // namespace bl::ui
