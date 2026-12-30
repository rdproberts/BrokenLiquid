#include "ui/board/BoardPage.h"

#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/ViewHud.h"
#include "ui/board/LayoutPanel.h"
#include "ui/board/SchematicView.h"

#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace bl::ui {

BoardPage::BoardPage(board::BoardDocument* document, QWidget* parent)
    : QWidget(parent), m_schematic(new SchematicView(document, this)), m_layout(new LayoutView(document, this)), m_stack(new QStackedWidget(this)) {
    setObjectName(QStringLiteral("BoardPage"));
    setFocusProxy(m_schematic);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_stack);
    auto* beside = new QSplitter(m_stack);
    beside->setChildrenCollapsible(false);
    beside->addWidget(m_layout);
    beside->addWidget(new LayoutPanel(m_layout, beside));
    beside->setStretchFactor(0, 1);
    beside->setStretchFactor(1, 0);
    beside->setSizes({900, 290});
    m_stack->addWidget(m_schematic);
    m_stack->addWidget(beside);
    connect(m_schematic, &SchematicView::layoutRequested, this, [this] { showLayout(true); });
    connect(m_layout, &LayoutView::pageRequested, this, &BoardPage::showPage);
}

bool BoardPage::showsLayout() const { return m_stack->currentIndex() == 1; }

bool BoardPage::sketching() const { return m_sketches && m_stack->currentWidget() == m_sketches; }

QWidget* BoardPage::shown() const { return sketching() ? static_cast<QWidget*>(m_sketches) : canvas(); }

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
    if (layout == showsLayout() && !sketching()) {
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
    if (!showsLayout() || !m_layout->reveal(component)) {
        showLayout(false);
        m_schematic->reveal(component);
    }
}

QWidget* boardPage(doc::DocumentBase* document, QWidget* parent) { return new BoardPage(qobject_cast<board::BoardDocument*>(document), parent); }

} // namespace bl::ui
