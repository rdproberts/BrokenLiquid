#include "ui/board/BoardPage.h"

#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/ViewHud.h"
#include "ui/board/CircuitPanel.h"
#include "ui/board/FilesPanel.h"
#include "ui/board/FindBar.h"
#include "ui/board/LayoutPanel.h"
#include "ui/board/SchematicView.h"
#include "ui/board/SolidPage.h"

#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace bl::ui {

BoardPage::BoardPage(board::BoardDocument* document, QWidget* parent)
    : QWidget(parent), m_schematic(new SchematicView(document, this)), m_layout(new LayoutView(document, this)),
      m_check(new CircuitPanel(document, this)), m_files(new FilesPanel(m_layout, this)),
      m_find(new FindBar(document, this)), m_stack(new QStackedWidget(this)) {
    setObjectName(QStringLiteral("BoardPage"));
    setFocusProxy(m_schematic);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_find);
    layout->addWidget(m_stack, 1);
    m_find->hide();
    connect(m_find, &FindBar::found, this, &BoardPage::bringUp);
    connect(m_find, &FindBar::closed, this, [this] {
        m_find->hide();
        focusProxy()->setFocus();
    });
    auto* beside = new QSplitter(m_stack);
    beside->setChildrenCollapsible(false);
    beside->addWidget(m_layout);
    beside->addWidget(m_files);
    beside->addWidget(new LayoutPanel(m_layout, beside));
    beside->setStretchFactor(0, 1);
    beside->setStretchFactor(1, 0);
    beside->setStretchFactor(2, 0);
    beside->setSizes({900, 340, 290});
    m_files->hide();
    auto* circuit = new QSplitter(m_stack);
    circuit->setChildrenCollapsible(false);
    circuit->addWidget(m_schematic);
    circuit->addWidget(m_check);
    circuit->setStretchFactor(0, 1);
    circuit->setStretchFactor(1, 0);
    circuit->setSizes({850, 340});
    m_check->hide();
    m_stack->addWidget(circuit);
    m_stack->addWidget(beside);
    connect(m_schematic, &SchematicView::layoutRequested, this, [this] { showLayout(true); });
    connect(m_layout, &LayoutView::pageRequested, this, &BoardPage::showPage);
    connect(m_schematic, &SchematicView::solidRequested, this, &BoardPage::solidRequested);
    connect(m_layout, &LayoutView::solidRequested, this, &BoardPage::solidRequested);
}

bool BoardPage::showsLayout() const { return m_stack->currentIndex() == 1; }

bool BoardPage::sketching() const { return m_sketches && m_stack->currentWidget() == m_sketches; }

bool BoardPage::showsSolid() const { return m_solid && m_stack->currentWidget() == m_solid; }

DocumentView* BoardPage::inner() const { return sketching() ? m_sketches : showsSolid() ? m_solid->view() : nullptr; }

QWidget* BoardPage::shown() const { return inner() ? static_cast<QWidget*>(inner()) : canvas(); }

SolidPage* BoardPage::makeSolidPage(CommandRegistry& registry) {
    if (!m_solid) {
        m_solid = new SolidPage(m_layout, registry, m_stack);
        m_stack->addWidget(m_solid);
        const auto update = [this] { m_solid->updateTabs(m_layout->pageNames()); };
        connect(m_layout->document(), &doc::DocumentBase::modelChanged, m_solid, update);
        connect(m_solid, &SolidPage::pageRequested, this, [this](int index) {
            const auto& pages = m_layout->document()->circuit().pages;
            if (index < pages.size()) {
                showPage(pages.at(index).id);
            } else {
                showLayout(true);
            }
        });
        update();
    }
    return m_solid;
}

void BoardPage::showSolid() {
    if (!m_solid || showsSolid()) {
        return;
    }
    m_stack->setCurrentWidget(m_solid);
    setFocusProxy(m_solid->view()->viewer());
    focusProxy()->setFocus();
    emit switched();
}

DocumentView* BoardPage::makeSketchView(CommandRegistry& registry) {
    if (!m_sketches) {
        const auto view = [](doc::DocumentBase*, QWidget* parent) -> QWidget* { return new render::OcctViewer(parent); };
        m_sketches = new DocumentView(&m_layout->document()->form(), registry, view, m_stack);
        m_sketches->hud()->hide(); // that of the board is there
        m_stack->addWidget(m_sketches);
    }
    return m_sketches;
}

void BoardPage::showSketches(bool on) {
    if (on == sketching() || (on && !m_sketches)) {
        return;
    }
    m_stack->setCurrentIndex(on ? m_stack->indexOf(m_sketches) : 1);
    setFocusProxy(on ? static_cast<QWidget*>(m_sketches->viewer()) : canvas());
    focusProxy()->setFocus();
    emit switched();
}

SheetCanvas* BoardPage::canvas() const { return showsLayout() ? static_cast<SheetCanvas*>(m_layout) : m_schematic; }

void BoardPage::showLayout(bool layout) {
    if (layout == showsLayout() && !inner()) {
        return;
    }
    m_stack->setCurrentIndex(layout ? 1 : 0);
    setFocusProxy(canvas());
    canvas()->setFocus();
    emit switched();
}

void BoardPage::showPage(const QUuid& page) {
    showLayout(false);
    m_schematic->showPage(page);
}

void BoardPage::reveal(const QUuid& component) {
    if (showsSolid() && m_solid->pick(component)) {
        return;
    }
    if (!showsLayout() || !m_layout->reveal(component)) {
        showLayout(false);
        m_schematic->reveal(component);
    }
}

bool BoardPage::bringUp(const board::Chosen& chosen) {
    return showsSolid() ? m_solid->bringUp(chosen) : showsLayout() ? m_layout->bringUp(chosen) : !sketching() && m_schematic->bringUp(chosen);
}

void BoardPage::startFinding() {
    if (!sketching()) {
        m_find->start();
    }
}

QWidget* boardPage(doc::DocumentBase* document, QWidget* parent) { return new BoardPage(qobject_cast<board::BoardDocument*>(document), parent); }

} // namespace bl::ui
