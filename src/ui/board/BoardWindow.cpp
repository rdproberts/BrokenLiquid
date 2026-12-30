// What the main window does for circuit boards.

#include "board/BoardDocument.h"
#include "board/PageEdit.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/HomePage.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardTreePanel.h"

#include <QDate>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {

board::BoardDocument* MainWindow::activeBoard() {
    return m_activeView ? qobject_cast<board::BoardDocument*>(m_activeView->base()) : nullptr;
}

board::BoardDocument* MainWindow::newBoard() {
    const bool ansi = Settings::global().get<std::string>("drawing.standard", "ISO") == "ANSI";
    board::Design design = board::newDesign(newDocumentUnits(), ansi ? drawing::DraftingStandard::Ansi : drawing::DraftingStandard::Iso);
    if (const auto by = QString::fromStdString(Settings::global().get<std::string>("drawing.drawnBy", "")); !by.isEmpty()) {
        design.drafting.title.push_back({QStringLiteral("DrawnBy"), by});
    }
    design.drafting.title.push_back({QStringLiteral("Date"), QDate::currentDate().toString(Qt::ISODate)});
    auto document = std::make_unique<board::BoardDocument>(nextTitle(board::kBoardType), std::move(design));
    board::BoardDocument* d = document.get();
    addDocument(std::move(document));
    showStatus(tr("New circuit board. This is a preview: its files may not open in later versions."));
    return d;
}

// Offers circuit boards, or does not, as chosen in Options.
void MainWindow::offerPreviews() {
    const bool on = Settings::global().get<bool>("ui.previewBoards", false);
    m_registry->action(QStringLiteral("file.new.board"))->setVisible(on);
    m_registry->action(QStringLiteral("file.gerberFolder"))->setVisible(on);
    updateBoardCommands();
    updateBoardImport();
    showElectrical();
    refreshCommandSearch();
    m_home->refresh();
}

void MainWindow::runBoardDemo() {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    addBoardPage();
    d->transact(tr("Place"), [](board::Design& design) {
        const electrical::Symbol* resistor = electrical::standardSymbols().find(QStringLiteral("resistor"));
        design.keep(*resistor);
        planar::Point last;
        for (int i = 0; i < 6; ++i) { // in a row, each joined to the next
            board::Component part{.id = QUuid::createUuid(), .reference = board::nextReference(design.circuit, resistor->prefix),
                                  .value = QStringLiteral("10k"), .symbol = resistor->name};
            const electrical::Pose pose{{(10 + 10 * i) * electrical::kGrid, 20 * electrical::kGrid}};
            const auto pins = design.symbols->pins(resistor->name, 1);
            board::Page& page = design.circuit.pages.front();
            page.symbols.append({QUuid::createUuid(), part.id, 1, pose});
            if (i > 0) {
                page.lines.append({QUuid::createUuid(), last, pose.apply(pins.front().at)});
            }
            last = pose.apply(pins.back().at);
            design.circuit.components.append(std::move(part));
        }
        return true;
    });
    m_boardTree->select(d->circuit().nets.isEmpty() ? QUuid() : d->circuit().nets.front().id);
    spdlog::info("demo board: {} pages, {} components, {} nets", d->circuit().pages.size(), d->circuit().components.size(),
                 d->circuit().nets.size());
}

} // namespace bl::ui
