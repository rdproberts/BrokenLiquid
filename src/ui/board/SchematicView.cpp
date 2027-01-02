#include "ui/board/SchematicView.h"

#include "ui/board/LayoutPage.h"

#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QToolTip>

namespace bl::ui {

SchematicView::Owner::Owner(SchematicView& v, board::BoardDocument* document)
    : SchematicPage(document, v, [&v](std::span<const SheetChange> changes) {
          v.updateItems(changes);
          v.update(); // the new wire path can lie outside the old strokes
      }), view(v) {}

QStringList SchematicView::Owner::pageNames() const { return SchematicPage::pageNames() << LayoutPage::tr("Layout") << LayoutPage::tr("3D"); }

bool SchematicView::Owner::goElsewhere(int index) {
    if (const qsizetype own = SchematicPage::pageNames().size(); index < own) {
        return false;
    } else if (index == own) {
        emit view.layoutRequested();
    } else {
        emit view.solidRequested();
    }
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
    if (!event->buttons() && !tool() && m_owner.jumps.markAt(toSheet(event->position()))) {
        setCursor(Qt::PointingHandCursor);
    }
}

void SchematicView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !tool() && m_owner.available()) {
        if (const auto jump = m_owner.jumps.at(document()->design(), m_owner.pageIndex(), toSheet(event->position()))) {
            if (jump->to) {
                go(*jump);
            } else {
                QMenu menu(this);
                addPlaces(menu, jump->from);
                menu.exec(event->globalPosition().toPoint());
            }
            return;
        }
    }
    SheetCanvas::mouseDoubleClickEvent(event);
}

bool SchematicView::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip && !tool() && m_owner.available()) {
        const auto* help = static_cast<QHelpEvent*>(event);
        if (const board::PageMark* mark = m_owner.jumps.markAt(toSheet(help->pos()))) {
            QToolTip::showText(help->globalPos(), mark->to ? tr("The signal goes on: %1. Double-click to go there.").arg(PageJumps::nameOf(document()->design(), *mark->to))
                                                           : tr("The signal is on more pages. Double-click to see them."), this);
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return SheetCanvas::event(event);
}

void SchematicView::go(const PageJumps::Jump& jump) {
    const board::SignalPlace to = *jump.to;
    m_owner.jumps.went(page(), jump);
    const double scale = zoom();
    showPage(document()->circuit().pages.at(to.page).id);
    if (!to.item.isNull()) {
        setSelection({to.item});
        lookAt({planar::toMm(to.at.x), planar::toMm(to.at.y)}, scale);
    }
}

void SchematicView::addPlaces(QMenu& menu, const QUuid& name) {
    const board::Design& design = document()->design();
    for (const board::SignalPlace& place : PageJumps::all(design, m_owner.pageIndex(), name)) {
        connect(menu.addAction(tr("Go to %1").arg(PageJumps::nameOf(design, place))), &QAction::triggered, this, [this, name, place] { go({name, place}); });
    }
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
            bring(p, item);
            return;
        }
    }
}

// Into the middle, when one looks at a part of the page that it is not in.
void SchematicView::bring(const board::Page& page, const QUuid& item) {
    std::optional<planar::Point> at;
    const auto look = [&](const auto& list, auto&& place) {
        for (const auto& one : list) {
            if (one.id == item) {
                at = place(one);
            }
        }
    };
    look(page.symbols, [](const auto& s) { return s.pose.at; });
    look(page.supplies, [](const auto& s) { return s.pose.at; });
    look(page.lines, [](const auto& l) { return planar::Point{(l.from.x + l.to.x) / 2, (l.from.y + l.to.y) / 2}; });
    for (const auto* list : {&page.labels}) look(*list, [](const auto& l) { return l.at; });
    look(page.junctions, [](const auto& j) { return j.at; });
    look(page.openMarks, [](const auto& m) { return m.at; });
    look(page.uses, [](const auto& u) { return u.at + u.size; });
    if (at) {
        const drawing::P2 place{planar::toMm(at->x), planar::toMm(at->y)};
        if (!QRectF(rect()).adjusted(40, 40, -40, -60).contains(toPixel(place))) {
            lookAt(place, zoom());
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
