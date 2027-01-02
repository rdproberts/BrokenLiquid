#include "ui/board/SchematicView.h"

#include "ui/board/ChoiceLink.h"
#include "ui/board/LayoutPage.h"

#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QToolTip>

#include <algorithm>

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
    m_link = new ChoiceLink(document->choice(), this, [this](const board::Chosen& chosen, bool bring) { light(chosen, bring); });
    connect(document, &doc::DocumentBase::modelChanged, this, [this] {
        const auto again = [this] {
            if (m_owner.find()) {
                rebuild();
            } else { // deleted, or not made any more
                pageChanged();
                emit pageShown(page());
            }
        };
        if (m_link->isForeign()) {
            m_link->quietly(again);
            m_link->refresh();
        } else {
            again(); // what was selected may be gone
        }
    });
    connect(this, &SheetCanvas::selectionChanged, this, [this] {
        if (!switchingPage() && !m_link->isShowing()) { // going to another page lets go of the symbols, and not of what is chosen
            choose();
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
        m_link->quietly([this] { pageChanged(); });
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

void SchematicView::bring(const planar::Bounds& box, double scale) {
    const QRectF seen = QRectF(rect()).adjusted(40, 40, -40, -60);
    if (box.empty() || seen.width() <= 0.0 || seen.height() <= 0.0) {
        return;
    }
    const drawing::P2 low{planar::toMm(box.low.x), planar::toMm(box.low.y)}, high{planar::toMm(box.high.x), planar::toMm(box.high.y)};
    if (zoom() > 0.0 && seen.contains(QRectF(toPixel(low), toPixel(high)).normalized().adjusted(-1, -1, 1, 1))) {
        return;
    }
    const double most = std::min(seen.width() / std::max(high.x - low.x, 1.0), seen.height() / std::max(high.y - low.y, 1.0));
    lookAt({0.5 * (low.x + high.x), 0.5 * (low.y + high.y)}, std::min(scale, most));
}

void SchematicView::light(const board::Chosen& chosen, bool isBrought) {
    const double scale = zoom();
    if (isBrought) {
        showPage(board::pageFor(document()->design(), document()->drawn(), chosen, page()));
    }
    clearSelection();
    const planar::Bounds box = m_owner.follow(chosen);
    if (isBrought) {
        bring(box, scale);
    }
    update();
}

void SchematicView::choose(const SheetHit* clicked, double reach) {
    if (!document()) {
        return;
    }
    const board::Design& design = document()->design();
    board::Chosen chosen = board::chosenOnPage(design, document()->drawn(), page(), selected());
    if (clicked) {
        const planar::Point at{planar::fromMm(clicked->at.x), planar::fromMm(clicked->at.y)};
        const board::Chosen pin = board::chosenPin(design, page(), at, planar::fromMm(reach));
        if (std::ranges::any_of(pin.pins, [&](const board::PinRef& one) { return chosen.parts.contains({one.path, one.component, {}}); })) {
            chosen.add(pin); // of the symbol that the click took, and not of one behind it
        }
    }
    if (clicked || m_owner.isFollowing()) {
        board::Chosen own = clicked ? chosen : board::Chosen();
        own.parts.clear(); // they are selected
        m_owner.follow(own);
        update();
    }
    m_link->set(std::move(chosen));
}

bool SchematicView::bringUp(const board::Chosen& chosen) {
    const QUuid to = board::pageFor(document()->design(), document()->drawn(), chosen, page());
    if (to.isNull()) {
        return false;
    }
    m_link->quietly([&] {
        const double scale = zoom();
        showPage(to);
        const board::Page& on = document()->circuit().pages.at(m_owner.pageIndex());
        const board::PageShows shows = board::shownOn(document()->design(), document()->drawn(), on, chosen);
        const QSet<QUuid>& symbols = shows.symbols.isEmpty() ? shows.boxes : shows.symbols;
        setSelection({symbols.begin(), symbols.end()});
        board::Chosen others = chosen;
        others.parts.clear();
        m_owner.follow(others);
        bring(shows.box, scale);
    });
    m_link->set(chosen);
    update();
    return true;
}

void SchematicView::showEvent(QShowEvent* event) {
    SheetCanvas::showEvent(event);
    m_link->refresh();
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
