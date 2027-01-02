// Connectors of a board: --smoke-demo board-connectors: the dialog, over a board with upright and lying ones. -wiring: the
// board twice in a wiring project, after two of its signals have changed places. -changes: what is told of that.

#include "bench/ConnectorBoard.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"
#include "electrical/BoardDevice.h"
#include "electrical/WiringDocument.h"
#include "core/Settings.h"
#include "python/Host.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QTemporaryDir>
#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {

void MainWindow::runConnectorsDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    bench::ConnectorBoard made(5);
    const auto keyOf = [&](std::size_t i) { return QString::fromStdString(board::solidKey({}, made.connectors[i])); };
    made.design.connectors.insert(keyOf(0), doc::BoardWay::Left);
    made.design.connectors.insert(keyOf(3), doc::BoardWay::No);
    if (demo == QLatin1String("board-connectors")) {
        newBoard()->transact(tr("Example"), [&](board::Design& now) {
            now = made.design;
            return true;
        });
        QApplication::processEvents();
        QTimer::singleShot(0, this, [this] { m_registry->trigger("board.connectors"); });
        return;
    }
    static const QTemporaryDir folder; // until the program ends
    const QString file = folder.filePath("Controller.blpcb");
    QString error;
    if (!board::saveDesign(made.design, file, &error)) {
        spdlog::error("demo {}: {}", demo.toStdString(), error.toStdString());
        return;
    }
    addDocument(python::newDocument(electrical::kElectricalType, tr("Cabinet"), newDocumentUnits(), *m_partCache));
    auto* d = qobject_cast<electrical::WiringDocument*>(activeView()->base());
    d->transact(tr("Example"), [&](electrical::Project& p) {
        p = electrical::addBoard(electrical::addBoard(std::move(p), file), file);
        for (int i = 0; i < 4; ++i) {
            p.wires.append({.number = QStringLiteral("W%1").arg(i + 1), .from = p.devices[0].pins[i].id, .to = p.devices[1].pins[i].id});
        }
        return true;
    });
    made.swap(1, 2, 3);
    board::saveDesign(made.design, file, &error);
    d->lookAtBoards();
    spdlog::info("demo {}: {} devices, {} different", demo.toStdString(), d->project().devices.size(), d->boardChanges().size());
    if (demo.endsWith(QLatin1String("-changes"))) {
        QTimer::singleShot(0, this, [this] { m_registry->trigger("electrical.boards"); });
    }
}

} // namespace bl::ui
