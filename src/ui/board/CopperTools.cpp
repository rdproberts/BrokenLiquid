#include "ui/board/CopperTools.h"

#include "board/LayoutLook.h"
#include "board/Taken.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/PropertyRows.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QShortcut>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using board::Contour;
using board::CopperArea;
using planar::Point;

namespace {

double lengthOf(Point way) { return std::hypot(static_cast<double>(way.x), static_cast<double>(way.y)); }

bool isCopper(const board::LayerLook& look) {
    const auto layer = board::boardLayer(look.layer);
    return layer && layer->kind == board::LayerKind::Copper;
}

// Somebody who works on layers sees them, and one of them before the other copper that can be seen.
void makeVisible(LayoutView& view, const QList<board::Layer>& layers) {
    view.changeLook([&](board::Look& look) {
        int copper = 0;
        for (board::LayerLook& l : look.layers) {
            l.visible = l.visible || std::ranges::any_of(layers, [&](board::Layer layer) { return board::sceneLayer(layer) == l.layer; });
            copper += l.visible && isCopper(l);
        }
        if (layers.size() == 1 && (copper > 1 || look.active)) {
            look.active = board::sceneLayer(layers.front());
        }
    });
}

} // namespace

// --- what they have in common --------------------------------------------------------------------------------

bool CopperTool::begin() {
    DocumentView* view = m_host.activeView();
    if (!view || !view->board()) {
        return false;
    }
    m_view = view->board()->layout();
    m_view->setTool(this);
    m_view->setFocus();
    return true;
}

void CopperTool::cancel() {
    if (m_view) {
        m_view->setDraft(std::nullopt);
    }
}

void CopperTool::sheetLeft() {
    m_at.reset();
    show();
}

const CopperArea* CopperTool::area(const QUuid& id) const { return document() ? document()->design().layout.areas.find(id) : nullptr; }

double CopperTool::pixels(Point a, Point b) const { return lengthOf(b - a) / reach(1.0); }

double CopperTool::reach(double pixels) const {
    const double scale = std::abs(m_view->toPixel({0, 1}).y() - m_view->toPixel({0, 0}).y()); // pixels to the millimetre
    return pixels / std::max(scale, 1e-9) * static_cast<double>(planar::kPerMm);
}

// --- drawing ---------------------------------------------------------------------------------------------------

// The next area starts with what the last one had.
static CopperArea& usual() {
    static CopperArea area;
    return area;
}

CopperArea DrawAreaCommand::firstArea() const {
    CopperArea first = usual();
    first.id = QUuid::createUuid();
    first.outline = {};
    first.fromEdge.reset();
    first.cuts.clear();
    first.locked = false;
    first.order = 0;
    if (!document()) {
        return first;
    }
    const board::Design& design = document()->design();
    const QList<board::NamedNet> nets = board::netsOnBoard(design);
    const QSet<QUuid> selected = board::netsOf(design.layout, m_view->selected());
    if (selected.size() == 1) {
        first.net = *selected.begin();
    } else if (std::ranges::none_of(nets, [&](const board::NamedNet& net) { return net.id == first.net; })) {
        const auto largest = std::ranges::max_element(nets, {}, &board::NamedNet::pins); // most often the ground
        first.net = largest == nets.end() ? QUuid() : largest->id;
    }
    const QList<board::Layer> layers = board::copperLayers(design.layout.stack);
    // On the layer that is worked on, or the last one if that can be seen, or what can be seen of the copper.
    const board::Look& look = m_view->layout().look();
    const auto worked = look.active ? board::boardLayer(*look.active) : std::nullopt;
    const auto isSeen = [&](board::Layer layer) {
        const auto of = std::ranges::find(look.layers, board::sceneLayer(layer), &board::LayerLook::layer);
        return of != look.layers.end() && of->visible;
    };
    const auto seen = std::ranges::find_if(layers, isSeen);
    if (worked && layers.contains(*worked)) {
        first.layer = *worked;
    } else if (usual().id.isNull() || !layers.contains(usual().layer) || !isSeen(usual().layer)) {
        first.layer = seen == layers.end() ? layers.last() : *seen;
    }
    return first;
}

void DrawAreaCommand::start() {
    if (!begin()) {
        return;
    }
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(tr("Click the corners. A double-click, the first corner or Enter closes the outline. Backspace takes the last corner back."));
    PanelGroup* boundary = panel.addGroup(cuts() ? tr("Piece") : tr("Boundary"));
    if (!cuts()) {
        m_area = firstArea();
        m_where = boundary->addChoice(tr("Goes"), {tr("Where I draw it"), tr("Along the board's edge")});
        m_where->setObjectName(QStringLiteral("AreaBoundary"));
        connect(m_where, &QComboBox::activated, this, [this](int index) { setAlongEdge(index == 1); });
    }
    m_sides = boundary->addChoice(tr("Sides (Tab)"), {tr("In any direction"), tr("In steps of 45\u00B0"), tr("Arcs")});
    m_sides->setObjectName(QStringLiteral("AreaSides"));
    connect(m_sides, &QComboBox::currentIndexChanged, this, [this] {
        m_over.reset();
        show();
        m_view->setFocus();
    });
    m_text = boundary->addText();
    if (!cuts()) {
        PanelGroup* copper = panel.addGroup(tr("Copper"));
        m_rows = new PropertyRows(copper, [this] { return m_view ? m_view->layout().unit() : board::BoardUnit::Millimetre; });
        connect(m_rows, &PropertyRows::said, this, [this](const QString& why) { m_host.showStatus(why, 6000); });
        connect(m_rows, &PropertyRows::changed, this, [this](const board::Property& property, const QVariant& to) {
            if (!document()) {
                return;
            }
            board::Design alone = document()->design();
            alone.layout.areas = {};
            alone.layout.areas.put(m_area);
            QString why;
            if (board::setProperty(alone, {m_area.id}, property.key, to, &why)) {
                m_area = *alone.layout.areas.find(m_area.id);
            } else if (!why.isEmpty()) {
                m_host.showStatus(why, 6000);
            }
            QMetaObject::invokeMethod(this, [this] { showRows(); }, Qt::QueuedConnection); // a row that goes may be what changed
        });
        showRows();
    }
    const auto key = [this](Qt::Key key, std::function<void()> run) {
        auto* shortcut = new QShortcut(QKeySequence(key), m_view);
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, std::move(run));
        connect(this, &QObject::destroyed, shortcut, &QObject::deleteLater);
    };
    key(Qt::Key_Tab, [this] { m_sides->setCurrentIndex((m_sides->currentIndex() + 1) % m_sides->count()); });
    key(Qt::Key_Backspace, [this] { back(); });
    show();
}

void DrawAreaCommand::showRows() {
    if (!document() || !m_rows) {
        return;
    }
    board::Design alone = document()->design();
    alone.layout.areas = {};
    alone.layout.areas.put(m_area);
    QList<board::Property> rows = board::propertiesOf(alone, {m_area.id});
    rows.removeIf([](const board::Property& p) { return p.key == QLatin1String("locked"); });
    m_rows->show(rows);
    makeVisible(*m_view, {m_area.layer});
    m_edge = alongEdge() ? board::boundaryOf(m_area, board::boardOf(document()->design())).rings() : std::vector<planar::Ring>();
    show();
}

void DrawAreaCommand::unitsChanged() {
    showRows();
    show();
}

void DrawAreaCommand::setAlongEdge(bool on) {
    if (on && document() && board::boardOf(document()->design()).empty()) {
        m_host.showStatus(tr("This board has no closed edge yet. Draw the area corner by corner."), 6000);
        m_where->setCurrentIndex(0);
        return;
    }
    m_area.fromEdge = on ? std::optional<planar::Length>(0) : std::nullopt;
    m_sides->setEnabled(!on);
    showRows();
}

int DrawAreaCommand::sides() const { return m_sides ? m_sides->currentIndex() : Any; }

bool DrawAreaCommand::canClose() const { return m_drawn.size() > 2 || (m_drawn.size() == 2 && (m_over || !m_drawn.bends.isEmpty())); }

Point DrawAreaCommand::aimed() const {
    if (canClose() && pixels(*m_at, m_drawn.front()) < 9.0) {
        return m_drawn.front();
    }
    return sides() == Steps && !m_drawn.isEmpty() ? board::inSteps(m_drawn.back(), *m_at) : *m_at;
}

void DrawAreaCommand::show() {
    if (!m_view || !document()) {
        return;
    }
    const LayoutPage& page = m_view->layout();
    board::AreaDraft draft;
    if (alongEdge()) {
        draft.rings = m_edge;
        m_text->setText(m_edge.empty()
                            ? tr("Nothing is left that far inside the edge.")
                            : tr("It goes along with the edge when that is changed. OK makes it."));
        m_view->setDraft(std::move(draft));
        return;
    }
    Contour way = m_drawn;
    draft.corners = m_drawn;
    if (m_over) {
        way.bends.insert(static_cast<int>(way.size()) - 1, *m_over);
        draft.middles << *m_over;
    }
    if (m_at) {
        const Point to = aimed();
        if (!m_drawn.isEmpty()) {
            draft.at = to;
            draft.text = m_over || sides() != Arcs ? board::shown(std::llround(lengthOf(to - m_drawn.back())), page.unit()) : tr("on the arc");
        }
        way << to;
    } else {
        way.bends.remove(static_cast<int>(way.size()) - 1);
    }
    if (way.size() > 1) {
        draft.way = board::along(way);
    }
    if (m_text) {
        m_text->setText(m_drawn.isEmpty()                 ? tr("Click the first corner.")
                        : m_over                          ? tr("Click the end of the arc.")
                        : sides() == Arcs                 ? tr("Click a point the arc goes through.")
                        : m_drawn.size() == 1             ? tr("One corner")
                                                          : tr("%1 corners").arg(m_drawn.size()));
    }
    m_view->setDraft(std::move(draft));
}

void DrawAreaCommand::sheetMoved(const SheetHit& hit) {
    m_at = placeOf(hit);
    if (!alongEdge()) {
        show();
    }
}

void DrawAreaCommand::sheetClicked(const SheetHit& hit) {
    if (alongEdge()) {
        return;
    }
    m_at = placeOf(hit);
    const Point at = aimed();
    if (canClose() && at == m_drawn.front()) {
        if (make()) {
            emit finishRequested();
        }
        return;
    }
    if (!m_drawn.isEmpty() && (at == m_drawn.back() || at == m_over)) {
        return; // the same place once more
    }
    if (sides() == Arcs && !m_over && !m_drawn.isEmpty()) {
        m_over = at;
    } else {
        if (m_over) {
            m_drawn.bends.insert(static_cast<int>(m_drawn.size()) - 1, *m_over);
            m_over.reset();
        }
        m_drawn << at;
    }
    emit stateChanged();
    show();
}

void DrawAreaCommand::sheetDoubleClicked(const SheetHit&) { // the first click of the two has set the last corner
    if (!alongEdge() && canClose() && make()) {
        emit finishRequested();
    }
}

void DrawAreaCommand::back() {
    if (m_over) {
        m_over.reset();
    } else if (!m_drawn.isEmpty()) {
        m_drawn.removeLast();
        m_drawn.bends.remove(static_cast<int>(m_drawn.size()) - 1); // the side that led to it
    }
    emit stateChanged();
    show();
}

bool DrawAreaCommand::enterPressed() {
    if (alongEdge() || m_drawn.isEmpty()) {
        return false; // as OK
    }
    if (make()) {
        emit finishRequested();
    }
    return true;
}

bool DrawAreaCommand::escapePressed() {
    if (alongEdge() || m_drawn.isEmpty()) {
        return false;
    }
    m_drawn = {};
    m_over.reset();
    emit stateChanged();
    show();
    return true;
}

bool DrawAreaCommand::make() {
    if (!document()) {
        return false;
    }
    const auto refuse = [this](const QString& why) {
        m_host.showStatus(why, 6000);
        return false;
    };
    Contour drawn = m_drawn;
    if (m_over) { // an arc back to the first corner
        drawn.bends.insert(static_cast<int>(drawn.size()) - 1, *m_over);
    }
    const board::Design& design = document()->design();
    QUuid made = m_area.id;
    if (alongEdge()) {
        if (m_edge.empty()) {
            return refuse(tr("Nothing is left that far inside the edge."));
        }
    } else if (const QString why = board::whyNot(drawn); !why.isEmpty()) {
        return refuse(why);
    }
    if (cuts()) {
        const CopperArea* from = area(m_cutFrom);
        if (!from) {
            return refuse(tr("The area is not there any more."));
        }
        const planar::Area region = board::boundaryOf(*from, board::boardOf(design)), piece = board::areaOf(drawn);
        if (region.intersect(piece).empty()) {
            return refuse(tr("That lies beside the area. Draw the piece where the area is."));
        }
        if (region.subtract(piece).empty()) {
            return refuse(tr("Nothing of the area would be left. Delete it instead."));
        }
        document()->transact(title(), [&](board::Design& d) { return d.layout.areas.edit(m_cutFrom, [&](CopperArea& a) { a.cuts << drawn; }); });
        made = m_cutFrom;
    } else {
        m_area.outline = alongEdge() ? Contour() : drawn;
        document()->transact(title(), [&](board::Design& d) {
            d.layout.areas.put(m_area);
            return true;
        });
        usual() = m_area;
    }
    m_done = true;
    m_view->setDraft(std::nullopt);
    m_view->setSelection({made});
    return true;
}

bool DrawAreaCommand::accept() {
    if (m_done) {
        return true;
    }
    if (!alongEdge() && m_drawn.isEmpty()) {
        m_host.showStatus(tr("Click the corners of the outline first."), 6000);
        return false;
    }
    return make();
}

// --- changing corners --------------------------------------------------------------------------------------------

void EditAreaCommand::start() {
    if (!begin()) {
        return;
    }
    m_host.panel().setMessage(tr("Drag a corner, or click it and click where it goes. Drag a side for one more corner. "
                                 "Delete takes the corner under the pointer away."));
    PanelGroup* group = m_host.panel().addGroup(tr("Boundary"));
    m_text = group->addText();
    m_middles = group->addChoice(tr("Dragging a side (Tab)"), {tr("Adds a corner"), tr("Bends it")});
    m_middles->setObjectName(QStringLiteral("AreaMiddles"));
    auto* line = new QWidget;
    auto* row = new QHBoxLayout(line);
    row->setContentsMargins(0, 0, 0, 0);
    const auto button = [&](const QString& text, std::function<void()> run) {
        auto* b = new QPushButton(text);
        b->setFocusPolicy(Qt::NoFocus);
        row->addWidget(b);
        connect(b, &QPushButton::clicked, this, std::move(run));
        return b;
    };
    m_remove = button(tr("Remove Corner"), [this] {
        m_near.reset();
        remove();
    });
    m_removeCut = button(tr("Remove Cut"), [this] { removeCut(); });
    m_removeCut->setToolTip(tr("The piece the last corner belongs to is filled again"));
    group->addRow({}, line);
    auto* tab = new QShortcut(QKeySequence(Qt::Key_Tab), m_view);
    tab->setContext(Qt::WidgetShortcut);
    connect(tab, &QShortcut::activated, this, [this] { m_middles->setCurrentIndex(1 - m_middles->currentIndex()); });
    connect(this, &QObject::destroyed, tab, &QObject::deleteLater);
    connect(document(), &doc::DocumentBase::modelChanged, this, &EditAreaCommand::documentChanged);
    documentChanged();
}

bool EditAreaCommand::hasOutline() const {
    const CopperArea* a = area(m_of);
    return a && !a->fromEdge;
}

QList<Contour> EditAreaCommand::contours() const {
    const CopperArea* a = area(m_of);
    return !a ? QList<Contour>() : a->fromEdge ? a->cuts : QList<Contour>{a->outline} + a->cuts;
}

Point EditAreaCommand::placeOf(const Handle& handle) const {
    const Contour contour = contours().at(handle.contour);
    return handle.side ? board::middleOf(contour, handle.number) : contour.at(handle.number);
}

std::optional<EditAreaCommand::Handle> EditAreaCommand::handleAt(Point at) const {
    const QList<Contour> all = contours();
    std::optional<Handle> best;
    double nearest = reach(9.0);
    const auto look = [&](const Handle& handle, double distance) {
        if (distance < nearest) {
            nearest = distance;
            best = handle;
        }
    };
    for (int c = 0; c < all.size(); ++c) {
        for (int i = 0; i < all[c].size(); ++i) look({c, i, false}, lengthOf(all[c][i] - at));
    }
    if (best) {
        return best; // a corner is what somebody means who points near one
    }
    for (int c = 0; c < all.size(); ++c) {
        for (int i = 0; i < all[c].size(); ++i) look({c, i, true}, board::nearestOn(all[c], i, at).distance);
    }
    return best;
}

std::optional<std::pair<EditAreaCommand::Handle, Contour>> EditAreaCommand::changed() const {
    const QList<Contour> all = contours();
    if (!m_held || !m_at || m_held->handle.contour >= all.size() || *m_at == m_held->from) {
        return std::nullopt;
    }
    Handle handle = m_held->handle;
    const Contour& contour = all[handle.contour];
    if (handle.number >= contour.size()) {
        return std::nullopt;
    }
    if (!handle.side) {
        return std::pair(handle, board::withCornerAt(contour, handle.number, *m_at));
    }
    const bool atMiddle = contour.bends.contains(handle.number) && pixels(m_held->from, board::middleOf(contour, handle.number)) < 9.0;
    if (m_middles->currentIndex() == 1 || atMiddle) {
        return std::pair(handle, board::withArc(contour, handle.number, *m_at, std::llround(reach(4.0))));
    }
    const Contour more = board::withNewCorner(contour, handle.number, m_held->from);
    handle = {handle.contour, handle.number + 1, false};
    return std::pair(handle, board::withCornerAt(more, handle.number, *m_at));
}

void EditAreaCommand::show() {
    if (!m_view || !area(m_of)) {
        return;
    }
    QList<Contour> all = contours();
    board::AreaDraft draft;
    const auto now = changed();
    if (now) {
        all[now->first.contour] = now->second;
        draft.at = m_at;
        draft.text = m_view->layout().placeText(*m_at);
    }
    for (const Contour& contour : all) {
        draft.rings.push_back(board::along(contour));
        draft.corners += contour;
        for (int i = 0; i < contour.size(); ++i) draft.middles << board::middleOf(contour, i);
    }
    const std::optional<Handle> marked = now ? std::optional(now->first) : m_held ? std::optional(m_held->handle) : m_near;
    if (marked && marked->contour < all.size() && marked->number < all[marked->contour].size()) {
        const Contour& contour = all[marked->contour];
        draft.held = !marked->side      ? contour[marked->number]
                     : m_at && !m_held ? board::nearestOn(contour, marked->number, *m_at).at
                                       : board::middleOf(contour, marked->number);
    }
    m_view->setDraft(std::move(draft));
    told();
}

void EditAreaCommand::told() {
    const QList<Contour> all = contours();
    const qsizetype cuts = all.size() - hasOutline();
    const QString pieces = cuts == 0 ? QString() : cuts == 1 ? tr("One piece is cut out of it.") : tr("%1 pieces are cut out of it.").arg(cuts);
    QString text = hasOutline() ? tr("%1 corners.").arg(all.front().size())
                                : tr("It goes along the board's edge, so only pieces cut out of it have corners here.");
    if (!pieces.isEmpty()) {
        text += QLatin1Char(' ') + pieces;
    }
    m_text->setText(text);
    m_remove->setEnabled(m_last && !m_last->side);
    m_removeCut->setEnabled(m_last && m_last->contour >= static_cast<int>(hasOutline()));
}

void EditAreaCommand::documentChanged() {
    if (!area(m_of)) {
        if (m_view) {
            m_view->setDraft(std::nullopt);
        }
        emit finishRequested(); // it has been undone, or deleted
        return;
    }
    const QList<Contour> all = contours();
    const auto gone = [&](const std::optional<Handle>& h) { return h && (h->contour >= all.size() || h->number >= all[h->contour].size()); };
    if (gone(m_last)) m_last.reset();
    if (gone(m_near)) m_near.reset();
    if (m_held && gone(m_held->handle)) m_held.reset();
    show();
}

bool EditAreaCommand::put(const QString& label, int contour, const std::optional<Contour>& to) {
    if (to) {
        if (const QString why = board::whyNot(*to); !why.isEmpty()) {
            m_host.showStatus(why, 6000);
            return false;
        }
    }
    const int cut = contour - static_cast<int>(hasOutline());
    return document()->transact(label, [&](board::Design& design) {
        return design.layout.areas.edit(m_of, [&](CopperArea& a) {
            if (cut < 0) {
                a.outline = to.value_or(a.outline);
            } else if (to) {
                a.cuts[cut] = *to;
            } else {
                a.cuts.removeAt(cut);
            }
        });
    });
}

void EditAreaCommand::take(const Handle& handle, Point at) {
    m_held = Held{handle, at};
    m_last = handle;
}

void EditAreaCommand::drop() {
    const auto now = changed();
    m_held.reset();
    if (now) {
        m_last = now->first;
        put(m_last->side ? tr("Bend Side") : tr("Move Corner"), now->first.contour, now->second);
    }
    show();
}

void EditAreaCommand::sheetMoved(const SheetHit& hit) {
    m_at = CopperTool::placeOf(hit);
    if (!m_held) {
        m_near = handleAt(LayoutPage::pointOf(hit.at));
        if (m_near && m_near->side) {
            m_at = LayoutPage::pointOf(hit.at);
        }
    }
    show();
}

void EditAreaCommand::sheetClicked(const SheetHit& hit) {
    if (m_held) {
        m_at = CopperTool::placeOf(hit);
        drop();
        return;
    }
    const Point at = LayoutPage::pointOf(hit.at);
    if (const auto handle = handleAt(at)) {
        take(*handle, handle->side ? at : placeOf(*handle));
        m_at = m_held->from;
    } else {
        m_last.reset();
    }
    show();
}

void EditAreaCommand::sheetReleased(const SheetHit& hit) {
    // Let go where it was taken, it stays on the pointer until the next click.
    if (m_held && pixels(m_held->from, LayoutPage::pointOf(hit.at)) > 6.0) {
        m_at = CopperTool::placeOf(hit);
        drop();
    }
}

bool EditAreaCommand::escapePressed() {
    if (!m_held) {
        return false;
    }
    m_held.reset();
    show();
    return true;
}

void EditAreaCommand::remove() {
    const auto bent = [this](const std::optional<Handle>& h) { return h && h->side && contours().at(h->contour).bends.contains(h->number); };
    const std::optional<Handle> which = m_near && (!m_near->side || bent(m_near)) ? m_near : m_last;
    m_held.reset();
    if (!which || (which->side && !bent(which))) {
        m_host.showStatus(tr("Point at a corner first."), 6000);
        show();
        return;
    }
    Contour contour = contours().at(which->contour);
    if (which->side) {
        contour.bends.remove(which->number);
    } else {
        contour = board::withoutCorner(contour, which->number);
    }
    m_near.reset(), m_last.reset();
    put(which->side ? tr("Straighten Side") : tr("Remove Corner"), which->contour, contour);
    show();
}

void EditAreaCommand::removeCut() {
    if (m_last && m_last->contour >= static_cast<int>(hasOutline())) {
        const int contour = m_last->contour;
        m_held.reset(), m_near.reset(), m_last.reset();
        put(tr("Remove Cut"), contour, std::nullopt);
        show();
    }
}

void EditAreaCommand::undo() {
    m_held.reset();
    if (document() && document()->canUndo()) {
        document()->undo();
    }
}

void EditAreaCommand::redo() {
    m_held.reset();
    if (document() && document()->canRedo()) {
        document()->redo();
    }
}

// --- copying -----------------------------------------------------------------------------------------------------

void CopyAreaCommand::start() {
    if (!begin()) {
        return;
    }
    m_host.panel().setMessage(tr("Choose the layers that get the same area, with the same net and settings."));
    PanelGroup* group = m_host.panel().addGroup(tr("Layers"));
    const board::Layout& layout = document()->design().layout;
    const QList<board::Layer> layers = board::copperLayers(layout.stack);
    for (const board::Layer& layer : layers) {
        const bool own = std::ranges::all_of(m_areas, [&](const QUuid& id) { return area(id) && area(id)->layer == layer; });
        QCheckBox* box = group->addCheck(board::titleOf(board::sceneLayer(layer)), false);
        box->setEnabled(!own);
        box->setChecked(!own && layers.size() == 2);
        m_layers.emplace_back(layer, box);
    }
    show();
}

void CopyAreaCommand::show() {
    if (!m_view || !document()) {
        return;
    }
    board::AreaDraft draft;
    const planar::Area board = board::boardOf(document()->design());
    for (const QUuid& id : m_areas) {
        if (const CopperArea* a = area(id)) {
            const auto rings = board::boundaryOf(*a, board).rings();
            draft.rings.insert(draft.rings.end(), rings.begin(), rings.end());
        }
    }
    m_view->setDraft(std::move(draft));
}

bool CopyAreaCommand::accept() {
    QList<board::Layer> to;
    for (const auto& [layer, box] : m_layers) {
        if (box->isChecked()) to << layer;
    }
    if (to.isEmpty() || !document()) {
        m_host.showStatus(tr("Choose at least one layer."), 6000);
        return false;
    }
    QList<QUuid> made;
    document()->transact(title(), [&](board::Design& design) {
        for (const QUuid& id : m_areas) made << board::copyArea(design, id, to);
        return !made.isEmpty();
    });
    if (made.isEmpty()) {
        m_host.showStatus(tr("These layers have such an area already."), 6000);
        return false;
    }
    makeVisible(*m_view, to);
    m_view->setDraft(std::nullopt);
    m_view->setSelection(made);
    return true;
}

} // namespace bl::ui
