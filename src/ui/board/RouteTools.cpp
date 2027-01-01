#include "ui/board/RouteTools.h"

#include "board/LayoutLook.h"
#include "board/Taken.h"
#include "ui/PropertyPanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using board::Layer;
using board::LayerKind;
using board::lengthOf;
using board::Piece;
using board::Rule;
using board::Track;
using planar::Length;
using planar::Point;

namespace {

Point nearestOn(const Track& t, Point p) {
    const auto way = board::along(t);
    Point best = t.from;
    for (std::size_t i = 1; i < way.size(); ++i) {
        const Point a = way[i - 1], d = way[i] - a;
        const double size = double(d.x) * double(d.x) + double(d.y) * double(d.y);
        if (size == 0.0) continue;
        const double part = std::clamp((double(p.x - a.x) * double(d.x) + double(p.y - a.y) * double(d.y)) / size, 0.0, 1.0);
        const Point at = a + Point{std::llround(part * double(d.x)), std::llround(part * double(d.y))};
        if (lengthOf(at - p) < lengthOf(best - p)) best = at;
    }
    return best;
}

bool isOn(const board::PlacedPad& pad, Layer layer) { return pad.pad.hole || (!layer.inner && pad.pad.bottom == layer.bottom); }

} // namespace

// --- what they have in common --------------------------------------------------------------------------------

void RouteTool::cancel() {
    if (m_view) {
        m_view->setRoute(std::nullopt);
        m_view->light({});
    }
}

std::optional<Layer> RouteTool::activeLayer() const {
    const board::Look& look = m_view->layout().look();
    const auto layers = board::copperLayers(document()->design().layout.stack);
    if (look.active) {
        if (const auto layer = board::boardLayer(*look.active); layer && layers.contains(*layer)) return layer;
    }
    return std::nullopt;
}

Point RouteTool::onGrid(Point at) const {
    board::SnapTo to = m_view->layout().snapping;
    to.pads = to.ends = to.centres = false; // those of other nets would only be in the way
    return m_view->layout().layout().snap(at, std::llround(reach(9.0)), m_view->layout().look(), to).at;
}

bool RouteTool::enforces() const { return !m_enforce || m_enforce->isChecked(); }

void RouteTool::addRules(PanelGroup* group) {
    m_enforce = group->addCheck(tr("Keep to the rules"), true);
    m_enforce->setObjectName(QStringLiteral("RouteRules"));
    m_enforce->setToolTip(tr("Off: what breaks a rule is made all the same, and marked with a cross on the board"));
    connect(m_enforce, &QCheckBox::toggled, this, [this] { show(); });
}

// The scene finds what can be seen near the pointer. On a wide pad its middle is meant, also near the edge.
std::optional<RouteTarget> RouteTool::target(Point at, const QUuid& net, Layer layer, bool pads, const QSet<QUuid>& without) const {
    const board::LayoutScene& shown = m_view->layout().layout();
    const board::Layout& layout = shown.design().layout;
    const auto layers = m_view->layout().look().frontToBack();
    const Length near = std::llround(reach(9.0));
    std::optional<RouteTarget> best;
    const auto offer = [&](RouteTarget item) {
        if (!best || lengthOf(item.at - at) < lengthOf(best->at - at)) best = std::move(item);
    };
    for (const int number : shown.scene().at(at, near, layers)) {
        const board::Shape& shape = shown.scene().shape(number);
        const auto on = board::boardLayer(shape.layer);
        if (!on || on->kind != LayerKind::Copper || shape.group.isNull() || without.contains(shape.id)) continue;
        if (!net.isNull() && (net != shape.group || layer != *on)) continue;
        if (const board::Via* via = layout.vias.find(shape.id)) {
            offer({via->at, shape.id, shape.group, layer, {Piece::Kind::Via, shape.id}});
        } else if (const Track* t = layout.tracks.find(shape.id)) {
            Point place = nearestOn(*t, at);
            for (const Point end : {t->from, t->to}) {
                if (lengthOf(end - at) <= double(near)) place = end;
            }
            offer({place, shape.id, shape.group, t->layer, {Piece::Kind::Track, shape.id}});
        } else if (const board::Placement* part = pads ? layout.placements.find(shape.id) : nullptr) {
            for (const board::PlacedPad& pad : shown.parts().pads(*part)) {
                if (pad.net == shape.group && isOn(pad, *on)) {
                    offer({pad.pad.at, shape.id, shape.group, pad.pad.hole ? layer : *on, {Piece::Kind::Pad, shape.id, pad.index}});
                }
            }
        }
    }
    return best;
}

// --- drawing ---------------------------------------------------------------------------------------------------

void TrackCommand::start() {
    if (!CopperTool::begin()) return;
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(tr("Click a pad, a via or a track to begin. Each click sets a corner. Click copper of the same net to finish, or "
                        "double-click anywhere. V puts a via and goes on to the next layer. Backspace takes the last click back."));
    PanelGroup* path = panel.addGroup(tr("Path"));
    m_style = path->addChoice(tr("Runs"), {tr("In steps of 45\u00B0"), tr("In any direction"), tr("With round corners")});
    m_style->setObjectName(QStringLiteral("RouteStyle"));
    m_diagonal = path->addCheck(tr("Diagonal piece first (Tab)"), false);
    m_diagonal->setObjectName(QStringLiteral("RouteDiagonal"));
    m_replace = path->addCheck(tr("Take the old way away"), false);
    m_replace->setObjectName(QStringLiteral("RouteReplace"));
    m_replace->setToolTip(tr("A second way between two places takes the place of the first, if that has no branches"));
    addRules(path);
    PanelGroup* sizes = panel.addGroup(tr("Sizes"));
    for (const auto& [which, label, name] : {std::tuple{Width, tr("Track (W)"), "RouteWidth"}, {ViaSize, tr("Via (D)"), "RouteViaSize"}, {ViaHole, tr("Hole (H)"), "RouteViaHole"}}) {
        QComboBox* box = m_sizes[which] = sizes->addChoice(label, {});
        box->setObjectName(QLatin1String(name));
        box->setEditable(true);
        box->setInsertPolicy(QComboBox::NoInsert);
        connect(box, &QComboBox::currentTextChanged, this, [this] { show(); });
    }
    auto* via = new QPushButton(tr("Via, and next layer (V)"));
    via->setObjectName(QStringLiteral("RouteVia"));
    via->setFocusPolicy(Qt::NoFocus);
    sizes->addRow({}, via);
    connect(via, &QPushButton::clicked, this, [this] { nextLayer(); });
    m_text = path->addText();
    connect(m_style, &QComboBox::currentIndexChanged, this, [this] {
        show();
        m_view->setFocus();
    });
    connect(m_diagonal, &QCheckBox::toggled, this, [this] { show(); });
    connect(document(), &doc::DocumentBase::modelChanged, this, [this] { emit stateChanged(); });
    m_view->installEventFilter(this);
    m_layer = activeLayer().value_or(Layer{});
    fillSizes(true);
    show();
}

void TrackCommand::cancel() {
    if (m_view) m_view->removeEventFilter(this);
    RouteTool::cancel();
}

void TrackCommand::unitsChanged() {
    fillSizes(false);
    show();
}

// The usual size of the net comes first, then what other rows of the rules have.
void TrackCommand::fillSizes(bool fresh) {
    if (!document()) return;
    const board::Design& design = document()->design();
    const board::RuleLookup lookup(design.rules, design.circuit);
    for (const auto& [which, rule] : {std::pair{Width, Rule::TrackWidth}, {ViaSize, Rule::ViaDiameter}, {ViaHole, Rule::ViaHole}}) {
        QComboBox* box = m_sizes[which];
        const auto before = sizeOf(which);
        const bool stays = !fresh && before && before != m_usual[which];
        const QSignalBlocker quiet(box);
        box->clear();
        const auto add = [&](Length size) {
            if (box->findData(qlonglong(size)) < 0) box->addItem(board::shown(size, m_view->layout().unit()), qlonglong(size));
        };
        const auto usual = lookup.find(rule, m_layer, m_net);
        m_usual[which] = usual ? std::optional(usual->value) : std::nullopt;
        if (usual) add(usual->value);
        for (const board::RuleRow& row : design.rules.rows()) {
            if (row.contains(rule)) add(row.value(rule));
        }
        if (stays) {
            add(*before);
            box->setCurrentIndex(box->findData(qlonglong(*before)));
        }
    }
}

// Of the list to the nanometre: what it shows is rounded in mil.
std::optional<Length> TrackCommand::sizeOf(Size which) const {
    const QComboBox* box = m_sizes[which];
    if (const int row = box->findText(box->currentText()); row >= 0) return Length(box->itemData(row).toLongLong());
    const auto typed = board::readLength(box->currentText(), m_view->layout().unit());
    return typed && *typed >= 2 && *typed <= 100 * planar::kPerMm ? typed : std::nullopt;
}

void TrackCommand::workOn(Layer layer) {
    m_layer = layer;
    m_view->changeLook([&](board::Look& look) {
        look.active = board::sceneLayer(layer);
        for (board::LayerLook& l : look.layers) l.visible = l.visible || l.layer == *look.active;
    });
    fillSizes(false);
}

void TrackCommand::begin(const RouteTarget& from) {
    clear();
    m_net = from.net;
    m_layer = from.layer;
    m_last = from.at;
    const board::Continuity& continuity = document()->continuity();
    const auto joined = continuity.joined(from.piece);
    const auto isHere = [&](const Piece& piece) { return std::ranges::binary_search(joined, piece); };
    for (const board::OpenLine& line : continuity.open(m_net)) {
        if (isHere(line.one)) m_open.push_back(line.to);
        if (isHere(line.other)) m_open.push_back(line.from);
    }
    m_view->light(m_net);
    fillSizes(true);
    emit stateChanged();
}

void TrackCommand::clear() {
    m_net = {};
    m_route = {};
    m_live = {};
    m_steps.clear();
    m_open.clear();
    m_trouble.clear();
}

void TrackCommand::tell(const QString& why) {
    m_trouble = why;
    m_host.showStatus(why, 6000);
}

void TrackCommand::show() {
    if (!m_view || !document() || !m_text) return;
    m_live = {.end = m_last};
    if (!isDrawing()) {
        m_text->setText(m_trouble.isEmpty() ? tr("Click where the track begins.") : m_trouble);
        m_view->setRoute(std::nullopt);
        return;
    }
    const auto width = sizeOf(Width);
    QString why = m_trouble;
    if (m_at && width) {
        const auto picked = target(*m_at, m_net, m_layer);
        const Track way{.net = m_net, .layer = m_layer, .width = *width, .from = m_last, .to = picked ? picked->at : onGrid(*m_at)};
        m_live = board::stroke(document()->check(), way, board::PathStyle(m_style->currentIndex()), m_diagonal->isChecked(), enforces());
        if (why.isEmpty() && m_live.by) why = board::reasonOf(*m_live.by, m_view->layout().unit());
        if (m_live.outside) why = tr("That is further out than a board can be.");
    } else if (!width) {
        why = tr("Type a width such as 0.25 mm.");
    }
    board::RouteDraft draft;
    draft.tracks = m_route.tracks;
    draft.vias = m_route.vias;
    draft.tracks.insert(draft.tracks.end(), m_live.tracks.begin(), m_live.tracks.end());
    draft.end = m_live.end;
    draft.text = why;
    if (!m_open.empty()) draft.towards = *std::ranges::min_element(m_open, {}, [&](Point p) { return lengthOf(p - m_live.end); });
    m_view->setRoute(std::move(draft));
    double length = 0.0;
    for (const auto* list : {&m_route.tracks, &m_live.tracks}) {
        for (const Track& t : *list) {
            const auto way = board::along(t);
            for (std::size_t i = 1; i < way.size(); ++i) length += lengthOf(way[i] - way[i - 1]);
        }
    }
    const QString now = tr("%1 on %2, %3 long").arg(board::netName(document()->design(), m_net), board::titleOf(board::sceneLayer(m_layer)),
                                                    board::shown(std::llround(length), m_view->layout().unit()));
    m_text->setText(why.isEmpty() ? now : now + QLatin1Char('\n') + why);
}

void TrackCommand::sheetMoved(const SheetHit& hit) {
    m_at = LayoutPage::pointOf(hit.at);
    m_trouble.clear();
    show();
}

void TrackCommand::keep() {
    if (m_live.tracks.empty()) return;
    m_route.tracks.insert(m_route.tracks.end(), m_live.tracks.begin(), m_live.tracks.end());
    m_last = m_live.end;
    m_live = {.end = m_last};
}

void TrackCommand::sheetClicked(const SheetHit& hit) {
    if (!document()) return;
    sheetMoved(hit);
    if (!isDrawing()) {
        const Layer layer = activeLayer().value_or(m_view->layout().look().fromBelow ? board::copperLayers(document()->design().layout.stack).last() : Layer{});
        if (const auto from = target(*m_at, {}, layer)) {
            begin(*from);
        } else {
            tell(tr("Click a pad, a via or a track that belongs to a net."));
        }
        show();
        return;
    }
    if (m_live.tracks.empty()) return;
    const auto picked = target(*m_at, m_net, m_layer);
    m_steps.push_back({m_route.tracks.size(), m_route.vias.size(), m_last, m_layer});
    keep();
    emit stateChanged();
    if (picked && picked->at == m_last) finish();
    show();
}

void TrackCommand::sheetDoubleClicked(const SheetHit&) { // the first click of the two has set the last corner
    if (isDrawing() && !m_route.empty()) {
        finish();
        show();
    }
}

bool TrackCommand::isJoinedAt(Point at) const {
    if (std::ranges::any_of(m_route.vias, [&](const board::Via& v) { return v.at == at; })) return true;
    const board::Layout& layout = document()->design().layout;
    if (std::ranges::any_of(layout.vias, [&](const board::Via& v) { return v.net == m_net && v.at == at; })) return true;
    const auto here = target(at, m_net, m_layer);
    if (!here || here->piece.kind != Piece::Kind::Pad || here->at != at) return false;
    const auto pads = m_view->layout().layout().parts().pads(*layout.placements.find(here->id));
    return std::ranges::any_of(pads, [&](const board::PlacedPad& p) { return p.index == here->piece.index && p.pad.hole && p.pad.hole->plated; });
}

void TrackCommand::nextLayer() {
    if (!isDrawing() || !document()) return;
    const QList<Layer> layers = board::copperLayers(document()->design().layout.stack);
    if (layers.size() < 2) {
        tell(tr("This board has one layer of copper."));
        show();
        return;
    }
    const Point at = m_live.tracks.empty() ? m_last : m_live.end;
    const Step step{m_route.tracks.size(), m_route.vias.size(), m_last, m_layer};
    if (!isJoinedAt(at)) {
        const auto size = sizeOf(ViaSize), hole = sizeOf(ViaHole);
        if (!size || !hole) {
            tell(tr("Type the sizes of the via, such as 0.6 mm and 0.3 mm."));
            show();
            return;
        }
        board::RouteEdit tried;
        tried.vias = m_route.vias;
        tried.vias.push_back({.id = QUuid::createUuid(), .net = m_net, .at = at, .size = *size, .hole = *hole});
        board::checkEdit(*document(), tried, enforces());
        if (!tried.problem.isEmpty()) {
            tell(tried.problem);
            show();
            return;
        }
        m_route.vias = std::move(tried.vias);
    }
    m_steps.push_back(step);
    keep();
    workOn(layers[(layers.indexOf(m_layer) + 1) % layers.size()]);
    emit stateChanged();
    show();
    m_view->setFocus();
}

void TrackCommand::back() {
    if (!isDrawing()) return;
    if (m_steps.empty()) {
        clear();
        m_view->light({});
    } else {
        const Step step = m_steps.back();
        m_steps.pop_back();
        m_route.tracks.resize(step.tracks);
        m_route.vias.resize(step.vias);
        m_last = step.last;
        if (m_layer != step.layer) workOn(step.layer);
    }
    m_trouble.clear();
    emit stateChanged();
    show();
}

bool TrackCommand::finish() {
    if (!isDrawing() || !document()) return false;
    if (m_route.empty()) {
        clear();
        return true;
    }
    board::RouteEdit edit = m_route;
    board::joinStraight(edit);
    if (m_replace->isChecked()) board::replaceRun(document()->design(), edit);
    board::checkEdit(*document(), edit, enforces());
    if (!edit.problem.isEmpty()) {
        tell(edit.problem);
        return false;
    }
    clear(); // the document tells its change at once
    document()->transact(title(), [&](board::Design& design) {
        edit.apply(design);
        return true;
    });
    m_view->light({});
    emit stateChanged();
    return true;
}

bool TrackCommand::accept() {
    if (!finish() && isDrawing()) {
        show();
        return false;
    }
    return true;
}

bool TrackCommand::enterPressed() {
    if (!isDrawing()) return false;
    keep();
    finish();
    show();
    return true;
}

bool TrackCommand::escapePressed() {
    if (!isDrawing()) return false;
    clear();
    m_view->light({});
    emit stateChanged();
    show();
    return true;
}

void TrackCommand::undo() {
    if (isDrawing()) {
        back();
    } else if (document()) {
        document()->undo();
        show();
    }
}

void TrackCommand::redo() {
    if (!isDrawing() && document()) {
        document()->redo();
        show();
    }
}

// While a track is drawn these keys are for it, and no shortcuts.
bool TrackCommand::eventFilter(QObject* watched, QEvent* event) {
    if (watched != m_view || !isDrawing() || (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)) {
        return InteractiveCommand::eventFilter(watched, event);
    }
    auto* key = static_cast<QKeyEvent*>(event);
    const int code = key->key();
    const int size = code == Qt::Key_W ? Width : code == Qt::Key_D ? ViaSize : code == Qt::Key_H ? ViaHole : -1;
    if (key->modifiers() != Qt::NoModifier || (size < 0 && code != Qt::Key_V && code != Qt::Key_Tab && code != Qt::Key_Backspace)) {
        return InteractiveCommand::eventFilter(watched, event);
    }
    event->accept();
    if (event->type() == QEvent::ShortcutOverride) return true;
    if (size >= 0) {
        QComboBox* box = m_sizes[std::size_t(size)];
        if (box->count() > 0) box->setCurrentIndex((box->currentIndex() + 1) % box->count());
    } else if (code == Qt::Key_V) {
        nextLayer();
    } else if (code == Qt::Key_Tab) {
        m_diagonal->toggle();
    } else {
        back();
    }
    return true;
}

// --- dragging --------------------------------------------------------------------------------------------------

void DragCopperCommand::start() {
    if (!CopperTool::begin()) return;
    m_host.panel().setMessage(tr("Drag a track, a corner or a via. What it is joined to follows and keeps its direction. Esc lets go."));
    PanelGroup* group = m_host.panel().addGroup(tr("Tracks"));
    addRules(group);
    m_text = group->addText();
    connect(document(), &doc::DocumentBase::modelChanged, this, [this] {
        m_held.reset();
        m_edit = {};
        emit stateChanged();
    });
    show();
}

void DragCopperCommand::show() {
    if (!m_view || !document() || !m_text) return;
    if (!m_held || !m_at) {
        m_edit = {};
        m_view->setRoute(std::nullopt);
        m_text->setText(tr("Take hold of a piece in its middle to slide it, or near its end to move the corner."));
        return;
    }
    // A corner or a via may be let go on other copper of its net.
    const board::Layout& layout = document()->design().layout;
    const Track* piece = layout.tracks.find(m_held->what.id);
    const bool corner = !piece || std::min(lengthOf(piece->from - m_held->from), lengthOf(piece->to - m_held->from)) <= reach(9.0);
    Point to = onGrid(*m_at);
    if (corner) {
        QSet<QUuid> moving{m_held->what.id};
        for (const Track& t : layout.tracks) {
            if (t.net == m_held->what.net && (t.from == m_held->from || t.to == m_held->from)) moving.insert(t.id);
        }
        if (const auto other = target(*m_at, m_held->what.net, m_held->what.layer, true, moving)) to = other->at;
    }
    m_edit = board::dragCopper(*document(), m_held->what.id, m_held->from, to, std::llround(reach(9.0)), enforces());
    board::RouteDraft draft{.tracks = m_edit.tracks, .vias = m_edit.vias, .refused = !m_edit.problem.isEmpty(), .end = to, .text = m_edit.problem};
    m_view->setRoute(std::move(draft));
    m_text->setText(m_edit.problem.isEmpty() ? m_view->layout().placeText(to) : m_edit.problem);
}

void DragCopperCommand::sheetMoved(const SheetHit& hit) {
    m_at = LayoutPage::pointOf(hit.at);
    if (m_held) show();
}

void DragCopperCommand::sheetClicked(const SheetHit& hit) {
    if (!document()) return;
    m_at = LayoutPage::pointOf(hit.at);
    if (m_held) {
        show();
        drop();
        return;
    }
    if (const auto what = target(*m_at, {}, activeLayer().value_or(Layer{}), false)) m_held = Held{*what, what->at, *m_at};
}

void DragCopperCommand::sheetReleased(const SheetHit& hit) {
    // Let go where it was taken, it stays on the pointer until the next click.
    if (m_held && pixels(m_held->pointer, LayoutPage::pointOf(hit.at)) > 6.0) {
        m_at = LayoutPage::pointOf(hit.at);
        show();
        drop();
    }
}

void DragCopperCommand::drop() {
    const board::RouteEdit edit = m_edit;
    m_held.reset();
    if (!edit.problem.isEmpty()) {
        m_host.showStatus(edit.problem, 6000);
    } else if (!edit.empty()) {
        document()->transact(title(), [&](board::Design& design) {
            edit.apply(design);
            return true;
        });
    }
    show();
}

bool DragCopperCommand::escapePressed() {
    if (!m_held) return false;
    m_held.reset();
    show();
    return true;
}

void DragCopperCommand::undo() {
    m_held.reset();
    document()->undo();
    show();
}

void DragCopperCommand::redo() {
    m_held.reset();
    document()->redo();
    show();
}

} // namespace bl::ui
