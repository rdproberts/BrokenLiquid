#include "ui/board/SchematicView.h"

#include "ui/board/LayoutPage.h"

#include <QMouseEvent>

namespace bl::ui {

SchematicView::Owner::Owner(SchematicView& v, board::BoardDocument* document)
    : SchematicPage(document, v, [&v](std::span<const SheetChange> changes) {
          v.updateItems(changes);
          v.update(); // the new wire path can lie outside the old strokes
      }), view(v) {}

QStringList SchematicView::Owner::pageNames() const { return SchematicPage::pageNames() << LayoutPage::tr("Layout"); }

bool SchematicView::Owner::goElsewhere(int index) {
    if (index < SchematicPage::pageNames().size()) {
        return false;
    }
    emit view.layoutRequested();
    return true;
}

void SchematicView::Owner::activatePage(int index) { // by its tab
    SchematicPage::activatePage(index);
    emit view.pageShown(shown());
}

SchematicView::SchematicView(board::BoardDocument* document, QWidget* parent) : SheetCanvas(m_owner, parent), m_owner(*this, document) {
    setObjectName(QStringLiteral("SchematicView"));
    setGrid(planar::toMm(electrical::kGrid));
    connect(document, &doc::DocumentBase::modelChanged, this, [this] {
        if (m_owner.find()) {
            rebuild();
        } else { // deleted, or not made any more
            pageChanged();
            emit pageShown(page());
        }
    });
    connect(document, &doc::DocumentBase::titleChanged, this, &SheetCanvas::rebuild);
    rebuild();
}

void SchematicView::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !tool() && document() && m_owner.light(hitAt(event->position()).annotation, true))
        update();
    SheetCanvas::mousePressEvent(event);
}

void SchematicView::mouseMoveEvent(QMouseEvent* event) {
    SheetCanvas::mouseMoveEvent(event);
    if (!event->buttons() && !tool() && document() && m_owner.light(hitAt(event->position()).annotation)) update();
}

void SchematicView::showPage(const QUuid& page) {
    if (page != m_owner.shown() && board::pageAt(document()->circuit(), page) >= 0) {
        m_owner.show(page);
        pageChanged();
        emit pageShown(page);
    }
}

void SchematicView::revealItem(const QUuid& item) {
    for (const board::Page& p : document()->circuit().pages) {
        if (electrical::idsOn(p).contains(item)) {
            showPage(p.id);
            setSelection({item});
            return;
        }
    }
}

void SchematicView::say(const QString& text, bool warns) {
    if (m_owner.say(text, warns)) {
        update();
    }
}

void SchematicView::reveal(const QUuid& component) {
    for (const board::Page& p : document()->circuit().pages) {
        QList<QUuid> symbols;
        for (const electrical::PlacedSymbol& s : p.symbols) {
            if (s.part == component) {
                symbols << s.id;
            }
        }
        if (!symbols.isEmpty()) {
            showPage(p.id);
            setSelection(symbols);
            return;
        }
    }
}

} // namespace bl::ui
