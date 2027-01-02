#include "ui/board/LayoutView.h"

#include "board/FormEdit.h"
#include "board/HandRoute.h"
#include "core/Settings.h"
#include "ui/Theme.h"
#include "ui/board/ChoiceLink.h"

#include <QApplication>
#include <QMouseEvent>
#include <QTimer>

namespace bl::ui {

QStringList LayoutView::Owner::pageNames() const {
    QStringList names;
    for (const board::Page& page : document()->circuit().pages) {
        names << page.name;
    }
    return names + LayoutPage::pageNames() << LayoutPage::tr("3D");
}

int LayoutView::Owner::pageIndex() const { return static_cast<int>(document()->circuit().pages.size()); }

bool LayoutView::Owner::goElsewhere(int index) {
    if (index < pageIndex()) {
        emit view.pageRequested(document()->circuit().pages.at(index).id);
    } else if (index > pageIndex()) {
        emit view.solidRequested();
    }
    return true;
}

void LayoutView::Owner::clicked(const SheetHit& hit, double reach) {
    LayoutPage::clicked(hit, reach);
    view.choose(board::chosenPad(layout(), hit.annotation, pointOf(hit.at), planar::fromMm(reach / 3), look())); // a small part is no larger than what is in reach
}

LayoutView::LayoutView(board::BoardDocument* document, QWidget* parent) : SheetCanvas(m_owner, parent), m_owner(*this, document) {
    setObjectName(QStringLiteral("LayoutView"));
    const Settings& settings = Settings::global();
    m_owner.changeLook([&](board::Look& look) { board::readLook(settings.get("board.layers", nlohmann::json::object()), look); });
    const auto flag = [&](const char* key, bool& value) { value = settings.get<bool>(key, value); };
    flag("board.take.tracks", m_owner.filter.tracks), flag("board.take.vias", m_owner.filter.vias), flag("board.take.parts", m_owner.filter.parts);
    flag("board.take.areas", m_owner.filter.areas), flag("board.take.texts", m_owner.filter.texts), flag("board.take.outline", m_owner.filter.board);
    flag("board.snap.grid", m_owner.snapping.grid), flag("board.snap.pads", m_owner.snapping.pads), flag("board.snap.ends", m_owner.snapping.ends);
    flag("board.snap.centres", m_owner.snapping.centres);
    m_owner.snapping.pitch = std::clamp<planar::Length>(settings.get<planar::Length>("board.snap.pitch", m_owner.snapping.pitch), 1'000, 100 * planar::kPerMm);
    m_slowFill = new QTimer(this);
    m_slowFill->setSingleShot(true);
    m_slowFill->setInterval(300);
    connect(m_slowFill, &QTimer::timeout, this, [this] {
        if (this->document() && this->document()->copper().isBusy()) {
            m_owner.copper.filling = true;
            boardChanged();
            emit contentsChanged();
        }
    });
    connect(document, &doc::DocumentBase::modelChanged, this, [this] {
        m_behind = true;
        if (isVisible()) {
            follow();
        }
    });
    document->copper().setMode(settings.get<bool>("board.fill.auto", true) ? board::CopperFill::Mode::Fill : board::CopperFill::Mode::Look);
    connect(&document->copper(), &board::CopperFill::changed, this, &LayoutView::copperChanged);
    m_link = new ChoiceLink(document->choice(), this, [this](const board::Chosen& chosen, bool bring) { light(chosen, bring); });
    connect(this, &SheetCanvas::selectionChanged, this, [this] {
        if (!m_link->isShowing()) {
            choose();
        }
    });
}

const board::LayoutScene& LayoutView::upToDate() {
    if (m_behind) {
        m_owner.follow(); // the canvas itself when it is shown
    }
    return m_owner.layout();
}

void LayoutView::light(const board::Chosen& chosen, bool bring) {
    clearSelection();
    const board::LayoutShows shows = board::shownOn(upToDate(), chosen);
    m_owner.lightUp(shows);
    boardChanged();
    if (bring) {
        showAll(shows.box);
    }
}

void LayoutView::choose(const board::Chosen& pad) {
    if (!document()) {
        return;
    }
    board::Chosen chosen = board::chosenOnBoard(document()->design(), selected());
    if (std::ranges::any_of(pad.pins, [&](const board::PinRef& pin) { return chosen.parts.contains({pin.path, pin.component, {}}); })) {
        chosen.add(pad);
    }
    board::Chosen own = chosen;
    own.parts.clear(); // they are selected
    m_owner.lightUp(board::shownOn(m_owner.layout(), own));
    boardChanged();
    m_link->set(std::move(chosen));
}

bool LayoutView::bringUp(const board::Chosen& chosen) {
    const board::LayoutShows shows = board::shownOn(upToDate(), chosen);
    if (shows.lit.isEmpty() && shows.pads.empty()) {
        return false;
    }
    QList<QUuid> parts;
    for (const QUuid& id : shows.lit) {
        if (document()->design().layout.placements.contains(id)) {
            parts << id;
        }
    }
    m_link->quietly([&] { setSelection(parts); });
    board::Chosen others = chosen;
    others.parts.clear();
    m_owner.lightUp(board::shownOn(m_owner.layout(), others));
    m_link->set(chosen);
    boardChanged();
    showAll(shows.box);
    return true;
}

void LayoutView::follow() {
    m_behind = false;
    m_owner.alarm = colorBlindSafe() ? QColor(230, 159, 0) : QColor(255, 92, 72);
    m_owner.follow();
    setGrid(m_owner.snapping.grid ? planar::toMm(m_owner.snapping.pitch) : 0.0);
    rebuild();
    if (!m_owner.copper.filling && document()->copper().isBusy()) {
        m_slowFill->start();
    }
    if (!m_owner.pins.empty()) { // they may have moved
        m_owner.pins = board::shownOn(m_owner.layout(), document()->choice().chosen()).pads;
    }
    m_link->refresh();
    emit contentsChanged();
}

void LayoutView::copperChanged() {
    m_slowFill->stop();
    m_owner.copper.filling = false;
    m_behind = true;
    if (isVisible()) {
        follow();
    }
}

void LayoutView::keep() {
    Settings& settings = Settings::global();
    settings.set("board.layers", board::toJson(m_owner.look()));
    settings.set("board.take.tracks", m_owner.filter.tracks);
    settings.set("board.take.vias", m_owner.filter.vias);
    settings.set("board.take.parts", m_owner.filter.parts);
    settings.set("board.take.areas", m_owner.filter.areas);
    settings.set("board.take.texts", m_owner.filter.texts);
    settings.set("board.take.outline", m_owner.filter.board);
    settings.set("board.snap.grid", m_owner.snapping.grid);
    settings.set("board.snap.pads", m_owner.snapping.pads);
    settings.set("board.snap.ends", m_owner.snapping.ends);
    settings.set("board.snap.centres", m_owner.snapping.centres);
    settings.set("board.snap.pitch", m_owner.snapping.pitch);
}

void LayoutView::changeLook(const std::function<void(board::Look&)>& change) {
    m_owner.changeLook(change);
    keep();
    boardChanged();
    emit lookChanged();
}

void LayoutView::setFilter(const board::LayoutFilter& filter) {
    m_owner.filter = filter;
    keep();
    emit lookChanged();
}

void LayoutView::setSnapping(const board::SnapTo& to) {
    m_owner.snapping = to;
    m_owner.snapping.origin = document()->design().layout.origin;
    keep();
    setGrid(to.grid ? planar::toMm(to.pitch) : 0.0);
    boardChanged();
    emit lookChanged();
}

void LayoutView::setMeasure(std::optional<LayoutPage::Measure> measure) {
    m_owner.measure = measure;
    boardChanged();
}

void LayoutView::setDraft(std::optional<board::AreaDraft> draft) {
    m_owner.draft = std::move(draft);
    redraw();
}

void LayoutView::setRoute(std::optional<board::RouteDraft> route) {
    m_owner.route = std::move(route);
    redraw();
}

void LayoutView::setFillsByItself(bool on) {
    Settings::global().set("board.fill.auto", on);
    for (QWidget* widget : QApplication::allWidgets()) {
        if (auto* view = qobject_cast<LayoutView*>(widget); view && view->document()) {
            view->document()->copper().setMode(on ? board::CopperFill::Mode::Fill : board::CopperFill::Mode::Look);
            emit view->lookChanged();
        }
    }
}

void LayoutView::centreOn(planar::Point at) {
    const QPointF off = toPixel({planar::toMm(at.x), planar::toMm(at.y)}) - QRectF(rect()).center();
    navigate({.x = -off.x() / height(), .y = off.y() / height()}, true);
}

void LayoutView::setRings(std::vector<planar::Point> at) {
    if (at != m_owner.rings) {
        m_owner.rings = std::move(at);
        redraw();
    }
}

void LayoutView::setFound(std::vector<planar::Point> at) {
    if (at != m_owner.found) {
        m_owner.found = std::move(at);
        redraw();
    }
}

void LayoutView::showAll(const planar::Bounds& box) {
    if (box.empty()) {
        return;
    }
    const auto pixel = [this](planar::Point p) { return toPixel({planar::toMm(p.x), planar::toMm(p.y)}); };
    const QRectF there = QRectF(pixel(box.low), pixel(box.high)).normalized().adjusted(-1, -1, 1, 1), seen = QRectF(rect()).adjusted(12, 12, -12, -12);
    if (seen.contains(there)) {
        return;
    }
    if (there.width() > seen.width() || there.height() > seen.height()) {
        fit();
    } else {
        centreOn({(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2});
    }
}

void LayoutView::selectAll() {
    const std::vector<QUuid> all = m_owner.layout().scene().inside(m_owner.layout().scene().bounds(), m_owner.look().frontToBack());
    setSelection(m_owner.chosen({all.begin(), all.end()}));
}

void LayoutView::light(const QUuid& net) {
    m_link->quietly([this] { clearSelection(); });
    board::Chosen chosen;
    if (!net.isNull()) {
        chosen.nets.insert(net);
    }
    m_owner.lightUp(board::LayoutShows{.lit = chosen.nets});
    boardChanged();
    m_link->set(std::move(chosen));
}

bool LayoutView::reveal(const QUuid& component) {
    QList<QUuid> parts;
    for (const board::Placement& p : document()->design().layout.placements) {
        if (p.component == component) {
            parts << p.id;
        }
    }
    if (!parts.isEmpty()) {
        setSelection(parts);
    }
    return !parts.isEmpty();
}

void LayoutView::setProperty(const board::Property& property, const QVariant& value) {
    QString why;
    if (board::isFormProperty(property.key)) {
        board::setFormProperty(*document(), selected(), property.key, value, &why);
    } else {
        document()->transact(tr("Change %1").arg(property.label), [&](board::Design& design) {
            return board::setProperty(design, selected(), property.key, value, &why) && board::checkCopper(*document(), design, &why);
        });
    }
    if (!why.isEmpty()) {
        emit said(why);
        emit contentsChanged(); // the box shows again what it is
    }
}

void LayoutView::showEvent(QShowEvent* event) {
    SheetCanvas::showEvent(event);
    if (m_behind) {
        follow();
    } else {
        m_link->refresh();
    }
}

void LayoutView::mouseMoveEvent(QMouseEvent* event) {
    SheetCanvas::mouseMoveEvent(event);
    const double scale = toPixel({0, 1}).y() - toPixel({0, 0}).y();
    const board::Snapped at = m_owner.snappedAt(LayoutPage::pointOf(toSheet(event->position())), 6.0 / std::max(std::abs(scale), 1e-6));
    const QString to = at.to == board::SnapKind::Pad      ? tr("pad")
                       : at.to == board::SnapKind::End    ? tr("end")
                       : at.to == board::SnapKind::Centre ? tr("centre")
                                                          : QString();
    emit pointedAt(to.isEmpty() ? m_owner.placeText(at.at) : tr("%1   (%2)").arg(m_owner.placeText(at.at), to));
}

void LayoutView::leaveEvent(QEvent* event) {
    SheetCanvas::leaveEvent(event);
    emit pointedAt({});
}

} // namespace bl::ui
