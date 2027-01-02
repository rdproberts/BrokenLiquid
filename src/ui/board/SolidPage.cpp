#include "ui/board/SolidPage.h"

#include "board/BoardDocument.h"
#include "board/Mounted.h"
#include "board/SolidBoard.h"
#include "board/SolidDocument.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/board/BoardPrints.h"
#include "ui/board/ChoiceLink.h"
#include "ui/board/LayoutView.h"

#include <gp_Ax3.hxx>

#include <QSignalBlocker>
#include <QTabBar>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

QUuid componentOf(const doc::BoardShape::Placement& p) { return board::partOfFace(p.identity()).value_or(board::PinRef()).component; }

} // namespace

void lookAtBoard(render::OcctViewer& viewer, bool below) {
    const gp_Dir eye(-0.30, -0.75, below ? -0.90 : 0.90); // from the front, a little from the left
    viewer.normalTo(gp_Ax3(gp::Origin(), eye, gp_Dir(0, 0, below ? -1 : 1).Crossed(eye)), true);
}

SolidPage::SolidPage(LayoutView* layoutView, CommandRegistry& registry, QWidget* parent) : QWidget(parent), m_document(layoutView->document()), m_layout(layoutView) {
    const auto view = [](doc::DocumentBase*, QWidget* above) -> QWidget* { return new render::OcctViewer(above); };
    m_view = new DocumentView(&m_document->solid(), registry, view, this);
    connect(m_view->viewer(), &render::OcctViewer::glReady, this, [viewer = m_view->viewer()] { // the views of a part have Y upwards, and it would stand on its edge
        lookAtBoard(*viewer);
    }, Qt::SingleShotConnection);
    m_tabs = new QTabBar(this); // as SheetCanvas has them
    m_tabs->setObjectName(QStringLiteral("SheetTabs"));
    m_tabs->setShape(QTabBar::RoundedSouth);
    m_tabs->setExpanding(false);
    m_tabs->setDocumentMode(true);
    m_tabs->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_view, 1);
    layout->addWidget(m_tabs);
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0 && index != m_tabs->count() - 1) {
            const QSignalBlocker quiet(m_tabs);
            m_tabs->setCurrentIndex(m_tabs->count() - 1); // for the next time
            emit pageRequested(index);
        }
    });
    connect(m_tabs, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& at) { emit tabMenuRequested(m_tabs->mapToGlobal(at), m_tabs->tabAt(at)); });

    m_link = new ChoiceLink(m_document->choice(), this, [this](const board::Chosen& chosen, bool bring) { light(chosen, bring); });
    connect(m_view->viewer(), &render::OcctViewer::selectionChanged, this, [this] {
        if (!m_link->isShowing()) {
            choose();
        }
    });
    const auto again = [this] { // the view has made its bodies again before
        if (!m_own.isEmpty()) {
            m_own = m_document->choice().chosen();
            lay(board::shownOnSolid(m_layout->upToDate(), m_own).copper);
        }
        m_link->refresh();
    };
    connect(&m_document->solid(), &doc::DocumentBase::modelChanged, this, again);
    connect(m_view->viewer(), &render::OcctViewer::glReady, this, again);
}

void SolidPage::lay(const std::vector<doc::PrintLayer>& copper) {
    render::OcctViewer* viewer = m_view->viewer();
    if (!m_copper.IsNull()) {
        viewer->remove(m_copper);
        m_copper.Nullify();
    }
    if (!copper.empty()) {
        m_copper = litPrint(copper);
        viewer->showOverlay(m_copper, true, false);
    }
}

void SolidPage::look(const board::Chosen& chosen, bool below) {
    render::OcctViewer* viewer = m_view->viewer();
    const planar::Bounds box = board::shownOn(m_layout->upToDate(), chosen).box;
    if (!viewer->isGlReady() || box.empty()) {
        return;
    }
    if (const bool isBelow = viewer->view()->Camera()->Direction().Z() > 0; isBelow != below && (!chosen.parts.isEmpty() || !chosen.pins.isEmpty())) {
        lookAtBoard(*viewer, below);
        return;
    }
    const QRectF room(viewer->rect());
    for (const planar::Point corner : {box.low, box.high, planar::Point{box.low.x, box.high.y}, planar::Point{box.high.x, box.low.y}}) {
        if (!room.contains(viewer->toWidget(gp_Pnt(planar::toMm(corner.x), planar::toMm(corner.y), 0)))) {
            viewer->fitAll();
            return;
        }
    }
}

board::SolidShows SolidPage::light(const board::Chosen& chosen, bool bring) {
    m_own = {};
    const board::SolidShows shows = board::shownOnSolid(m_layout->upToDate(), chosen);
    QList<QUuid> bodies;
    for (const std::string& part : shows.parts) {
        bodies << doc::boardPartId(board::solidFeature(), part);
    }
    m_view->selectBodies(bodies);
    emit m_view->viewer()->selectionChanged(static_cast<int>(m_view->selectedBodies().size())); // for the window
    lay(shows.copper);
    if (bring) {
        look(chosen, shows.bottom);
    }
    return shows;
}

void SolidPage::choose() {
    board::Chosen chosen;
    const auto picks = m_view->viewer()->selection();
    const QList<QUuid> bodies = m_view->selectedBodies();
    for (const doc::Feature& f : m_view->document()->model().features) {
        for (const auto& p : f.board->placements) {
            if (const auto part = board::partOfFace(p.identity()); part && bodies.contains(doc::boardPartId(f.id, p.identity()))) {
                chosen.parts.insert(*part);
            }
        }
    }
    m_own = {};
    if (picks.size() == 1) {
        if (const auto lead = board::partOfFace(kernel::boardRole(board::boardFace(m_view->document()->model(), picks.front().local)))) {
            m_own = board::chosenLead(m_layout->upToDate(), *lead);
        } else if (const auto at = m_view->viewer()->pickedPoint(); at && chosen.parts.isEmpty()) { // the plate
            const double middle = 0.5 * planar::toMm(m_document->design().layout.stack.thickness());
            m_own = board::chosenOnFace(m_layout->upToDate(), {planar::fromMm(at->X()), planar::fromMm(at->Y())}, at->Z() < middle);
        }
    }
    lay(board::shownOnSolid(m_layout->upToDate(), m_own).copper);
    chosen.add(m_own);
    m_link->set(std::move(chosen));
}

bool SolidPage::bringUp(const board::Chosen& chosen) {
    board::SolidShows shows;
    m_link->quietly([&] { shows = light(chosen, true); });
    m_own = chosen;
    m_own.parts.clear();
    m_link->set(chosen);
    return !shows.parts.empty() || !shows.copper.empty();
}

void SolidPage::updateTabs(const QStringList& names) {
    const QSignalBlocker quiet(m_tabs);
    while (m_tabs->count() > names.size()) {
        m_tabs->removeTab(m_tabs->count() - 1);
    }
    for (int i = 0; i < static_cast<int>(names.size()); ++i) {
        if (i >= m_tabs->count()) {
            m_tabs->addTab(names[i]);
        } else {
            m_tabs->setTabText(i, names[i]);
        }
    }
    m_tabs->setCurrentIndex(m_tabs->count() - 1);
}

QUuid SolidPage::picked() const {
    const QList<QUuid> bodies = m_view->selectedBodies();
    if (bodies.isEmpty()) {
        return {};
    }
    for (const doc::Feature& f : m_view->document()->model().features) {
        for (const auto& p : f.board->placements) {
            if (bodies.contains(doc::boardPartId(f.id, p.identity()))) {
                return componentOf(p);
            }
        }
    }
    return {};
}

bool SolidPage::pick(const QUuid& component) {
    for (const doc::Feature& f : m_view->document()->model().features) {
        for (const auto& p : f.board->placements) {
            if (componentOf(p) == component) {
                m_view->selectBodies({doc::boardPartId(f.id, p.identity())});
                const int count = static_cast<int>(m_view->selectedBodies().size());
                emit m_view->viewer()->selectionChanged(count);
                return count > 0;
            }
        }
    }
    return false;
}

void SolidPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    m_document->solid().setLive(true);
    m_link->refresh();
}

void SolidPage::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    m_document->solid().setLive(false);
}

} // namespace bl::ui
