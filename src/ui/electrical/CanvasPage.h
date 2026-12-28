#pragma once

// The canvas keeps just the displayed page. The owner supplies its contents and owns all edits.
#include "drawing/Output.h"
#include "sketch/Geometry.h"

#include <QHash>
#include <QPainter>
#include <QList>

#include <algorithm>
#include <cmath>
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

struct SheetOwner {
    virtual ~SheetOwner() = default;
    virtual bool available() const { return true; }
    virtual QStringList pageNames() const = 0;
    virtual int pageIndex() const = 0;
    virtual void activatePage(int index) = 0;
    virtual SheetPage page() const = 0;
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
        m_selection.removeIf([this](const QUuid& id) { return !m_indices.contains(id); });
        return resized;
    }

    void switchPage(int index) {
        if (index < 0 || index >= m_owner.pageNames().size() || index == m_owner.pageIndex()) {
            return;
        }
        finish(false);
        m_selection.clear();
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
        if (m_pitch && !hit.snap) {
            hit.snap = snapped(at);
        }
        return hit;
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
        return result;
    }

    void select(const QList<QUuid>& ids) { m_selection = ids; }
    const QList<QUuid>& selected() const { return m_selection; }

    void preview(const SheetHit& pressed, drawing::P2 at) {
        if (!m_moving) {
            m_moving = pressed;
            m_movedIds = m_selection;
        }
        m_owner.previewMove(m_movedIds, *m_moving, snapped(at) - snapped(m_moving->at));
    }

    void finish(bool keep) {
        if (m_moving) {
            const auto pressed = *m_moving;
            m_moving.reset();
            m_owner.finishMove(m_movedIds, pressed, keep);
        }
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
    size_t paintPage(QPainter& p, const QRectF& area, const QColor& background, QPointF origin, double scale,
                     const QRect& patch = {}) const {
        p.save();
        if (!patch.isEmpty()) {
            p.setClipRect(patch, Qt::IntersectClip);
        }
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(area, background);
        const QRectF paper(origin - QPointF(0, m_display.height * scale),
                           origin + QPointF(m_display.width * scale, 0));
        p.fillRect(paper.translated(3, 3), QColor(0, 0, 0, 60));
        p.fillRect(paper, Qt::white);
        p.translate(origin);
        p.scale(scale, -scale);
        const auto exposed = p.transform().inverted().mapRect(patch.isEmpty() ? area : QRectF(patch));
        if (m_pitch * scale >= 6) {
            p.setPen(QPen(QColor(170, 180, 190), 0));
            const auto region = exposed.intersected(QRectF(0, 0, m_display.width, m_display.height));
            for (double y = std::ceil(region.top() / m_pitch) * m_pitch; y <= region.bottom(); y += m_pitch) {
                for (double x = std::ceil(region.left() / m_pitch) * m_pitch; x <= region.right(); x += m_pitch) {
                    p.drawPoint(QPointF(x, y));
                }
            }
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
    const drawing::Box2* frame(const QUuid& id) const {
        for (const auto& [key, box] : m_frames) {
            if (key == id) {
                return &box;
            }
        }
        return nullptr;
    }

    SheetOwner& m_owner;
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
