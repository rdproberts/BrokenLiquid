#pragma once

// The canvas keeps just the displayed page. The owner supplies its contents and owns all edits.
#include "board/Scene.h"
#include "drawing/Output.h"
#include "sketch/Geometry.h"

#include <QHash>
#include <QPainter>
#include <QList>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <span>

namespace bl::ui {

// What is under the mouse on a sheet.
struct SheetHit {
    QUuid view;       // the view the place is in (or the line belongs to); null: the sheet
    QUuid annotation; // the annotation there, if any
    int line = -1;    // the view's projected line there
    bool cutting = false; // on the cutting line or detail circle of `view`
    drawing::P2 at;   // sheet coordinates
    // On or near a picked point of `line`: one of its ends, or the middle of a circle.
    std::optional<drawing::P2> snap;

    bool empty() const { return view.isNull() && annotation.isNull(); }
};

// A running command that takes picks on the sheet.
class SheetTool {
public:
    virtual ~SheetTool() = default;

    enum Wanted { Nothing = 0, Lines = 1, Views = 2, Annotations = 4 };
    virtual int wanted() const { return Nothing; } // what lights up under the mouse
    virtual void sheetMoved(const SheetHit&) {}
    virtual void sheetClicked(const SheetHit&) {}
    virtual void sheetDoubleClicked(const SheetHit& hit) { sheetClicked(hit); }
    virtual void sheetReleased(const SheetHit&) {} // the button that clicked, wherever the mouse is now
    virtual void sheetLeft() {}
    // Not found under the mouse: what the command is placing follows it.
    virtual bool ignores(const QUuid& /*viewOrAnnotation*/) const { return false; }
    // Drawn on top of the sheet, in the accent colour.
    virtual std::vector<drawing::Item> overlay() const { return {}; }
};

struct SheetPage {
    drawing::Display display;
    QList<QUuid> ids; // that can be selected, besides those of the items: some may show nothing now
    QHash<QUuid, QColor> marked;
    // Some items have a selectable interior or a frame instead of highlighted strokes.
    std::vector<std::pair<QUuid, drawing::Box2>> interiors, frames;
};

// A board under the items of a page. Both stay with the owner, and outlive the canvas.
struct BoardUnder {
    board::Scene* scene = nullptr; // none: a sheet of paper
    const board::Look* look = nullptr;
};

struct SheetWindow { // what can be seen of it
    drawing::Box2 seen;
    double scale = 1.0; // pixels per mm
    std::function<QPointF(drawing::P2)> pixel;
};

struct SheetOwner {
    virtual ~SheetOwner() = default;
    virtual bool available() const { return true; }
    virtual QStringList pageNames() const = 0;
    virtual int pageIndex() const = 0;
    virtual void activatePage(int index) = 0;
    virtual SheetPage page() const = 0;
    // With one, the page has no paper. The graphics card draws the board where it can, and the items come on top.
    virtual BoardUnder board() { return {}; }
    // What a rectangle around all of these selects.
    virtual QList<QUuid> chosen(const QList<QUuid>& ids) const { return ids; }
    // Whether these are moved from one point of the grid to another.
    virtual bool onGrid(const QList<QUuid>& /*ids*/) const { return true; }
    // False: a drag draws a rectangle, wherever it starts.
    virtual bool movable() const { return true; }
    // True: another canvas shows this page, and has been brought up.
    virtual bool goElsewhere(int /*page*/) { return false; }
    // Of the things on a board, those a click takes; and where a tool finds a place, if not on the canvas's own grid.
    virtual bool pickable(const QUuid& /*id*/) const { return true; }
    virtual std::optional<drawing::P2> snap(drawing::P2 /*at*/, double /*reach*/) const { return std::nullopt; }
    // After a click has selected what is there, or nothing.
    virtual void clicked(const SheetHit&, double /*reach*/) {}
    // Over everything else, in the pixels of the canvas.
    virtual void paintOver(QPainter&, const SheetWindow&) const {}
    virtual void refineHit(SheetHit&, const QUuid&, double, const SheetTool&) const {}
    virtual void previewMove(const QList<QUuid>& ids, const SheetHit& pressed, drawing::P2 delta) = 0;
    virtual void finishMove(const QList<QUuid>& ids, const SheetHit& pressed, bool keep) = 0;
    virtual void nudge(const QList<QUuid>& ids, drawing::P2 delta) = 0;
};

// A patch replaces existing strokes in place, preserving their paint order. Rebuild for insertions or removals.
struct SheetChange {
    size_t index;
    drawing::Item item;
};

// Page operations in paper millimetres, also usable without a window.
class CanvasPage {
public:
    explicit CanvasPage(SheetOwner& owner) : m_owner(owner) {}

    bool reload() {
        auto next = m_owner.page();
        const bool resized = std::abs(m_display.width - next.display.width) > 1e-6 ||
                             std::abs(m_display.height - next.display.height) > 1e-6;
        m_display = std::move(next.display);
        m_marked = std::move(next.marked);
        m_frames = std::move(next.frames);
        m_interiors = std::move(next.interiors);
        m_indices.clear();
        for (const auto& [id, box] : m_frames) {
            m_indices[id];
        }
        for (const auto& id : next.ids) {
            m_indices[id];
        }
        m_boxes.clear();
        m_boxes.reserve(m_display.items.size());
        for (const auto& item : m_display.items) {
            if (!item.owner.isNull()) {
                m_indices[item.owner].push_back(m_boxes.size());
            }
            m_boxes.push_back(item.box());
        }
        m_board = m_owner.board();
        auto left = m_selection;
        left.removeIf([this](const QUuid& id) { return !m_indices.contains(id) && !(m_board.scene && m_board.scene->contains(id)); });
        select(left);
        return resized;
    }

    void switchPage(int index) {
        if (index < 0 || index >= m_owner.pageNames().size() || index == m_owner.pageIndex()) {
            return;
        }
        finish(false);
        select({});
        point({});
        m_owner.activatePage(index);
        reload();
    }

    void grid(double pitch) { m_pitch = std::isfinite(pitch) && pitch > 0 ? pitch : 0; }

    drawing::P2 snapped(drawing::P2 at) const {
        return m_pitch > 0 ? drawing::P2{std::round(at.x / m_pitch) * m_pitch,
                                       std::round(at.y / m_pitch) * m_pitch} : at;
    }

    SheetHit hit(drawing::P2 at, double reach, const SheetTool* tool = nullptr) const {
        using namespace drawing;
        SheetHit hit;
        hit.at = at;
        const int wanted = tool ? tool->wanted() : SheetTool::Views | SheetTool::Annotations;
        double nearestNote = 1e300, nearestLine = 1e300;
        QUuid lineView, cuttingView;
        for (size_t i = 0; i < m_display.items.size(); ++i) {
            const Item& item = m_display.items[i];
            if (item.owner.isNull() || !m_boxes[i].grown(reach).contains(hit.at) || (tool && tool->ignores(item.owner))) {
                continue;
            }
            double d = 1e300;
            if (const Curve2* c = std::get_if<Curve2>(&item.shape)) {
                d = drawing::distanceTo(*c, hit.at);
            } else {
                d = m_boxes[i].contains(hit.at) ? 0.0 : 0.9 * reach; // a text, an arrow head
            }
            if (d > reach) {
                continue;
            }
            if (frame(item.owner)) {
                if (item.layer == drawing::Layer::Cutting) {
                    cuttingView = item.owner;
                }
                // Hidden and smooth lines only where there is nothing better.
                const double handicap = item.layer == drawing::Layer::Visible ? 0.0 : 0.5 * reach;
                if (item.line >= 0 && d + handicap < nearestLine) {
                    nearestLine = d + handicap;
                    hit.line = item.line;
                    lineView = item.owner;
                }
            } else if (d <= nearestNote) {
                nearestNote = d;
                hit.annotation = item.owner;
            }
        }
        if (hit.annotation.isNull() && m_board.scene) {
            const QList<QUuid> there = under(at, reach, tool);
            hit.annotation = there.isEmpty() ? QUuid() : there.front();
        }
        if (hit.annotation.isNull()) {
            for (const auto& [id, box] : m_interiors) {
                if (box.contains(at) && !(tool && tool->ignores(id))) {
                    hit.annotation = id;
                }
            }
        }
        double smallest = 1e300;
        for (const auto& [id, box] : m_frames) {
            const double size = box.width() * box.height();
            if (box.contains(at) && size < smallest && !(tool && tool->ignores(id))) {
                smallest = size;
                hit.view = id;
            }
        }
        if (tool && (wanted & SheetTool::Lines)) {
            hit.view = hit.line >= 0 ? lineView : hit.view;
            m_owner.refineHit(hit, lineView, reach, *tool);
        } else if (!cuttingView.isNull() && hit.annotation.isNull()) {
            hit.view = cuttingView;
            hit.cutting = true;
        }
        if (!hit.snap) {
            hit.snap = m_owner.snap(at, reach);
        }
        if (m_pitch && !hit.snap) {
            hit.snap = snapped(at);
        }
        return hit;
    }

    // Everything on the board that can be picked at this place, in the order one gets at it.
    QList<QUuid> under(drawing::P2 at, double reach, const SheetTool* tool = nullptr) const {
        QList<QUuid> ids;
        if (m_board.scene) {
            for (const int n : m_board.scene->at(pointOf(at), planar::fromMm(reach), m_board.look->frontToBack())) {
                const QUuid& id = m_board.scene->shape(n).id;
                if (!ids.contains(id) && !(tool && tool->ignores(id)) && m_owner.pickable(id)) {
                    ids << id;
                }
            }
        }
        return ids;
    }
    // What one more click at the same place takes: what lies below the thing that is selected, and after the last the first.
    QUuid below(drawing::P2 at, double reach) const {
        const QList<QUuid> all = under(at, reach);
        const qsizetype now = m_selection.size() == 1 ? all.indexOf(m_selection.front()) : -1;
        return all.isEmpty() ? QUuid() : all[(now + 1) % all.size()];
    }

    QList<QUuid> inRectangle(const drawing::Box2& area) const {
        std::vector<std::pair<size_t, QUuid>> found; // in the order they are drawn, the same every time
        for (auto it = m_indices.cbegin(); it != m_indices.cend(); ++it) {
            drawing::Box2 bounds;
            if (const auto* box = frame(it.key())) {
                bounds = *box;
            } else {
                for (auto i : it.value()) {
                    bounds.add(m_boxes[i]);
                }
            }
            if (!bounds.isEmpty() && area.contains(bounds)) {
                found.emplace_back(it.value().empty() ? m_boxes.size() : it.value().front(), it.key());
            }
        }
        std::ranges::sort(found);
        QList<QUuid> result;
        for (const auto& [index, id] : found) {
            result.append(id);
        }
        if (m_board.scene) {
            planar::Bounds box;
            box.add(pointOf({area.x0, area.y0}));
            box.add(pointOf({area.x1, area.y1}));
            for (const QUuid& id : m_board.scene->inside(box, m_board.look->frontToBack())) {
                result.append(id);
            }
        }
        return result;
    }

    void select(const QList<QUuid>& ids) {
        m_selection = ids;
        if (m_board.scene) {
            m_board.scene->mark(board::Selected, {ids.begin(), ids.end()});
        }
    }
    const QList<QUuid>& selected() const { return m_selection; }
    // Shows what is under the pointer on a board. The canvas does it for the items of the page.
    void point(const QUuid& id) {
        if (m_board.scene) {
            m_board.scene->mark(board::Pointed, id.isNull() ? QSet<QUuid>() : QSet<QUuid>{id});
        }
    }

    const BoardUnder& board() const { return m_board; }
    bool mirrored() const { return m_board.look && m_board.look->fromBelow; }
    drawing::Box2 extent() const { // of the paper, or of what is on the board
        drawing::Box2 box;
        if (!m_board.scene) {
            box.add(drawing::P2{0, 0});
            box.add(drawing::P2{m_display.width, m_display.height});
        } else if (const auto all = m_board.scene->bounds(); !all.empty()) {
            box.add(drawing::P2{planar::toMm(all.low.x), planar::toMm(all.low.y)});
            box.add(drawing::P2{planar::toMm(all.high.x), planar::toMm(all.high.y)});
        }
        return box;
    }

    void preview(const SheetHit& pressed, drawing::P2 at) {
        if (!m_moving) {
            m_moving = pressed;
            m_movedIds = m_selection;
        }
        const bool steps = m_owner.onGrid(m_movedIds);
        m_owner.previewMove(m_movedIds, *m_moving, steps ? snapped(at) - snapped(m_moving->at) : at - m_moving->at);
    }

    void finish(bool keep) {
        if (m_moving) {
            const auto pressed = *m_moving;
            m_moving.reset();
            m_owner.finishMove(m_movedIds, pressed, keep);
        }
    }

    std::vector<SheetChange> itemsOf(const QSet<QUuid>& ids) const { // as they are shown now
        std::vector<SheetChange> items;
        for (const QUuid& id : ids) {
            for (const size_t i : m_indices.value(id)) {
                items.push_back({i, m_display.items[i]});
            }
        }
        return items;
    }

    // Dirty both the old and new bounds. An unchanged stroke crossing either needs painting too.
    std::optional<drawing::Box2> replace(std::span<const SheetChange> changes) {
        for (const auto& [i, item] : changes) {
            if (i >= m_boxes.size() || item.owner != m_display.items[i].owner) {
                return {};
            }
        }
        drawing::Box2 dirty;
        for (const auto& [i, item] : changes) {
            dirty.add(m_boxes[i]);
            m_display.items[i] = item;
            m_boxes[i] = item.box();
            dirty.add(m_boxes[i]);
        }
        return dirty;
    }

    // Include stroke width, the selection outline and antialiasing on both sides of the repair.
    static QRect patchRect(const drawing::Box2& dirty, QPointF origin, double scale) {
        const auto box = dirty.grown(1.0 + 3.0 / scale);
        return QRectF(origin + QPointF(box.x0 * scale, -box.y1 * scale),
                      origin + QPointF(box.x1 * scale, -box.y0 * scale)).toAlignedRect();
    }

    // Paint a complete page, or a clipped repair on the existing backing store. Return strokes painted.
    // The board under it has been painted before, and the points of its grid where `points` is false.
    size_t paintPage(QPainter& p, const QRectF& area, const QColor& background, QPointF origin, double scale,
                     const QRect& patch = {}, bool points = true) const {
        p.save();
        if (!patch.isEmpty()) {
            p.setClipRect(patch, Qt::IntersectClip);
        }
        p.setRenderHint(QPainter::Antialiasing);
        if (!m_board.scene) {
            p.fillRect(area, background);
            const QRectF paper(origin - QPointF(0, m_display.height * scale),
                               origin + QPointF(m_display.width * scale, 0));
            p.fillRect(paper.translated(3, 3), QColor(0, 0, 0, 60));
            p.fillRect(paper, Qt::white);
        }
        p.translate(origin);
        p.scale(mirrored() ? -scale : scale, -scale);
        const auto exposed = p.transform().inverted().mapRect(patch.isEmpty() ? area : QRectF(patch));
        if (const double pitch = gridShown(scale); points && pitch > 0) {
            p.setPen(QPen(m_board.scene ? m_board.look->grid : QColor(170, 180, 190), 0));
            const auto region = m_board.scene ? exposed : exposed.intersected(QRectF(0, 0, m_display.width, m_display.height));
            const QPointF from = m_board.scene ? QPointF(planar::toMm(m_board.look->gridAt.x), planar::toMm(m_board.look->gridAt.y)) : QPointF();
            QList<QPointF> all;
            // By their numbers, not by adding up: a repair puts each on the pixel it was on.
            for (double row = std::ceil((region.top() - from.y()) / pitch); from.y() + row * pitch <= region.bottom(); ++row) {
                for (double column = std::ceil((region.left() - from.x()) / pitch); from.x() + column * pitch <= region.right(); ++column) {
                    all.append({from.x() + column * pitch, from.y() + row * pitch});
                }
            }
            p.drawPoints(all.constData(), static_cast<int>(all.size()));
        }
        drawing::PaintOptions options;
        options.minWidth = 1.0 / scale;
        if (!m_marked.isEmpty()) {
            options.color = [this](const drawing::Item& item) { return m_marked.value(item.owner); };
        }
        size_t count = m_boxes.size();
        if (patch.isEmpty()) {
            drawing::paint(p, m_display, options);
        } else {
            const drawing::Box2 box{exposed.left(), exposed.top(), exposed.right(), exposed.bottom()};
            const auto visible = box.grown(1.0 + 2.0 / scale);
            std::vector<drawing::Item> items;
            for (size_t i = 0; i < m_boxes.size(); ++i) {
                if (visible.overlaps(m_boxes[i])) {
                    items.push_back(m_display.items[i]);
                }
            }
            drawing::paint(p, items, options);
            count = items.size();
        }
        p.restore();
        return count;
    }

protected:
    double gridShown(double scale) const { // mm from point to point; 0: they would be too close together
        double pitch = m_pitch;
        while (m_board.scene && pitch > 0 && pitch * scale < 12) { // on a board every tenth point stays
            pitch *= 10;
        }
        return pitch * scale >= 6 ? pitch : 0;
    }

    const drawing::Box2* frame(const QUuid& id) const {
        for (const auto& [key, box] : m_frames) {
            if (key == id) {
                return &box;
            }
        }
        return nullptr;
    }

    static planar::Point pointOf(drawing::P2 p) { return {planar::fromMm(p.x), planar::fromMm(p.y)}; }

    SheetOwner& m_owner;
    BoardUnder m_board;
    drawing::Display m_display;
    std::vector<drawing::Box2> m_boxes;
    QHash<QUuid, std::vector<size_t>> m_indices;
    QList<QUuid> m_selection;

private:
    QHash<QUuid, QColor> m_marked;
    std::vector<std::pair<QUuid, drawing::Box2>> m_frames, m_interiors;
    double m_pitch = 0;
    std::optional<SheetHit> m_moving;
    QList<QUuid> m_movedIds;
};

} // namespace bl::ui
