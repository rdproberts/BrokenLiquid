#include "ui/Share.h"

#include "assembly/AssemblyDocument.h"
#include "doc/Document.h"
#include "exchange/Share.h"
#include "ui/DocumentView.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>

#include <spdlog/spdlog.h>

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

} // namespace bl::ui
