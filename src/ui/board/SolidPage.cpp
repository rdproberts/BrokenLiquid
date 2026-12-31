#include "ui/board/SolidPage.h"

#include "board/BoardDocument.h"
#include "board/SolidDocument.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"

#include <gp_Ax3.hxx>

#include <QSignalBlocker>
#include <QTabBar>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

// The last id of a part's key is that of its component, those before are of the blocks it is in.
QUuid componentOf(const doc::BoardShape::Placement& p) { return QUuid::fromString(QString::fromStdString(p.identity()).section(QLatin1Char('.'), -1)); }

} // namespace

void lookAtBoard(render::OcctViewer& viewer, bool below) {
    const gp_Dir eye(-0.30, -0.75, below ? -0.90 : 0.90); // from the front, a little from the left
    viewer.normalTo(gp_Ax3(gp::Origin(), eye, gp_Dir(0, 0, below ? -1 : 1).Crossed(eye)), true);
}

SolidPage::SolidPage(board::BoardDocument* document, CommandRegistry& registry, QWidget* parent) : QWidget(parent), m_document(document) {
    const auto view = [](doc::DocumentBase*, QWidget* above) -> QWidget* { return new render::OcctViewer(above); };
    m_view = new DocumentView(&document->solid(), registry, view, this);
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
}

void SolidPage::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    m_document->solid().setLive(false);
}

} // namespace bl::ui
