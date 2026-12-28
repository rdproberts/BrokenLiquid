// What the main window does for circuit boards.

#include "board/BoardDocument.h"
#include "core/Settings.h"
#include "python/Host.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/HomePage.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"

#include <QLabel>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {

// There until the schematic can be drawn.
QWidget* boardPage(doc::DocumentBase*, QWidget* parent) {
    auto* page = new QLabel(MainWindow::tr("Circuit boards are a preview. This board's pages, components and nets are in the tree on the left; "
                                           "scripts and AI assistants can change them. Drawing the circuit here comes next."),
                            parent);
    page->setObjectName(QStringLiteral("BoardPage"));
    page->setAlignment(Qt::AlignCenter);
    page->setWordWrap(true);
    page->setMargin(60);
    page->setFocusPolicy(Qt::StrongFocus);
    return page;
}

board::BoardDocument* MainWindow::activeBoard() {
    return m_activeView ? qobject_cast<board::BoardDocument*>(m_activeView->base()) : nullptr;
}

board::BoardDocument* MainWindow::newBoard() {
    auto document = python::newDocument(board::kBoardType, nextTitle(board::kBoardType), newDocumentUnits(), *m_partCache);
    auto* d = static_cast<board::BoardDocument*>(document.get());
    addDocument(std::move(document));
    showStatus(tr("New circuit board. This is a preview: its files may not open in later versions."));
    return d;
}

void MainWindow::addBoardPage() {
    if (board::BoardDocument* d = activeBoard()) {
        const QUuid id = QUuid::createUuid();
        d->transact(tr("New Page"), [&](board::Design& design) {
            auto& pages = design.circuit.pages;
            pages.append(board::Page{.id = id, .name = tr("Page %1").arg(pages.size() + 1)});
            return true;
        });
        m_boardTree->select(id);
    }
}

void MainWindow::makeBoardTree() {
    m_boardTree = new BoardTreePanel(this);
    connect(m_boardTree, &BoardTreePanel::pageAddRequested, this, &MainWindow::addBoardPage);
    connect(m_boardTree, &BoardTreePanel::renameRequested, this, [this](const QUuid& page, const QString& name) {
        if (board::BoardDocument* d = activeBoard()) {
            d->transact(tr("Rename Page"), [&](board::Design& design) {
                for (board::Page& p : design.circuit.pages) {
                    if (p.id == page) {
                        p.name = name;
                    }
                }
                return true;
            });
        }
    });
    connect(m_boardTree, &BoardTreePanel::deleteRequested, this, [this](const QUuid& page) {
        board::BoardDocument* d = activeBoard();
        if (!d) {
            return;
        }
        d->transact(tr("Delete Page"), [&](board::Design& design) { return deletePage(design.circuit, page); });
        showStatus(tr("Deleted the page and the components drawn on it alone. Ctrl+Z brings them back."));
    });
}

// Offers circuit boards, or does not, as chosen in Options.
void MainWindow::offerPreviews() {
    const bool on = Settings::global().get<bool>("ui.previewBoards", false);
    for (const auto& kind : python::documentTypes().all()) {
        if (QAction* a = kind.preview ? m_registry->action(QStringLiteral("file.new.") + kind.type.key) : nullptr) {
            a->setVisible(on);
        }
    }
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
