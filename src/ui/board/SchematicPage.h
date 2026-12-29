#pragma once

// One page of a circuit at a time, for the canvas. Usable without a window.

#include "board/BoardDocument.h"
#include "board/PageEdit.h"
#include "ui/electrical/CanvasPage.h"

#include <QCoreApplication>
#include <QPointer>

#include <functional>
#include <utility>

namespace bl::ui {

class SchematicPage : public SheetOwner {
    Q_DECLARE_TR_FUNCTIONS(SchematicPage)
public:
    // `update` paints items in another place, as SheetCanvas::updateItems does.
    SchematicPage(board::BoardDocument* document, const CanvasPage& canvas, std::function<void(std::span<const SheetChange>)> update)
        : m_document(document), m_canvas(canvas), m_update(std::move(update)) {
        find();
    }

    board::BoardDocument* document() const { return m_document; }
    QUuid shown() const { return m_page; }
    void show(const QUuid& page) { m_page = page; }
    // After a change of the design. False: the page is gone, and another one is shown.
    bool find() {
        m_moving.clear();
        const auto& pages = m_document->circuit().pages;
        if (board::pageAt(m_document->circuit(), m_page) >= 0) {
            return true;
        }
        m_page = pages.isEmpty() ? QUuid() : pages.front().id;
        return false;
    }

    bool available() const override { return m_document && !m_document->circuit().pages.isEmpty(); }

    QStringList pageNames() const override {
        QStringList names;
        for (const board::Page& page : m_document->circuit().pages) {
            names << page.name;
        }
        return names;
    }

    int pageIndex() const override { return std::max(0, board::pageAt(m_document->circuit(), m_page)); }
    void activatePage(int index) override { m_page = m_document->circuit().pages.at(index).id; }

    SheetPage page() const override {
        const board::Design& design = m_document->design();
        const board::Page& page = here();
        SheetPage out;
        out.display = board::displayOf(design, pageIndex(), m_document->title());
        const QSet<QUuid> ids = electrical::idsOn(page);
        out.ids = {ids.begin(), ids.end()};
        // A symbol can be picked anywhere inside it, not only on its lines.
        const auto inside = [&](const electrical::Symbol* symbol, int unit, const electrical::Pose& pose, const QUuid& id) {
            if (!symbol || unit > symbol->units.size()) {
                return;
            }
            const drawing::Box2 own = electrical::boxOf(symbol->units[unit - 1], design.drafting.symbols);
            drawing::Box2 box;
            for (const drawing::P2 corner : {drawing::P2{own.x0, own.y0}, drawing::P2{own.x1, own.y1}}) {
                box.add(mm(pose.apply(planar::Point{planar::fromMm(corner.x), planar::fromMm(corner.y)})));
            }
            out.interiors.emplace_back(id, box);
        };
        QHash<QUuid, const board::Component*> parts;
        for (const board::Component& c : design.circuit.components) {
            parts.insert(c.id, &c);
        }
        for (const electrical::BlockUse& u : page.uses) {
            drawing::Box2 box;
            box.add(mm(u.at));
            box.add(mm(u.at + u.size));
            out.interiors.emplace_back(u.id, box);
        }
        for (const electrical::PlacedSymbol& s : page.symbols) {
            const board::Component* c = parts.value(s.part);
            inside(c ? design.symbols->find(c->symbol) : nullptr, s.unit, s.pose, s.id);
        }
        for (const electrical::Supply& s : page.supplies) {
            inside(design.symbols->find(s.symbol), 1, s.pose, s.id);
        }
        return out;
    }

    // Not the texts of symbols that are among them: these go along anyway.
    QList<QUuid> chosen(const QList<QUuid>& ids) const override {
        const QSet<QUuid> all(ids.begin(), ids.end());
        QList<QUuid> out;
        for (const QUuid& id : ids) {
            if (const auto text = board::textOf(m_document->design(), here(), id); !text || !all.contains(text->symbol)) {
                out << id;
            }
        }
        return out;
    }

    // Texts go anywhere; what wires meet stays on the grid.
    bool onGrid(const QList<QUuid>& ids) const override {
        return !std::ranges::all_of(ids, [&](const QUuid& id) { return board::textOf(m_document->design(), here(), id).has_value(); });
    }

    void previewMove(const QList<QUuid>& ids, const SheetHit&, drawing::P2 by) override {
        if (m_moving.empty()) {
            m_moving = m_canvas.itemsOf(board::withTexts(m_document->design(), here(), {ids.begin(), ids.end()}));
        }
        const planar::Point to{planar::fromMm(by.x), planar::fromMm(by.y)};
        if (to == m_by) {
            return; // still at the same point of the grid
        }
        m_by = to;
        std::vector<SheetChange> now = m_moving;
        for (SheetChange& change : now) {
            change.item = drawing::moved(std::move(change.item), by);
        }
        m_update(now);
    }

    void finishMove(const QList<QUuid>& ids, const SheetHit&, bool keep) override {
        const std::vector<SheetChange> before = std::exchange(m_moving, {});
        const planar::Point by = std::exchange(m_by, planar::Point{});
        if (by == planar::Point{}) {
            return;
        }
        if (!keep || !move(ids, by)) {
            m_update(before);
        }
    }

    // The canvas asks for a millimetre, or for ten with Shift.
    void nudge(const QList<QUuid>& ids, drawing::P2 by) override {
        const std::int64_t step = (std::abs(by.x + by.y) > 5.0 ? 10 : 1) * (onGrid(ids) ? electrical::kGrid : electrical::kGrid / 4);
        const auto way = [step](double v) { return v > 0.0 ? step : v < 0.0 ? -step : std::int64_t{0}; };
        move(ids, {way(by.x), way(by.y)});
    }

private:
    static drawing::P2 mm(planar::Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }
    const board::Page& here() const { return m_document->circuit().pages.at(pageIndex()); }

    bool move(const QList<QUuid>& ids, planar::Point by) {
        const QUuid page = m_page; // a change of the design may end with another one shown
        return m_document->transact(tr("Move"), [&](board::Design& design) {
            return board::transform(design, page, {ids.begin(), ids.end()}, {by});
        });
    }

    QPointer<board::BoardDocument> m_document;
    const CanvasPage& m_canvas;
    std::function<void(std::span<const SheetChange>)> m_update;
    QUuid m_page;
    std::vector<SheetChange> m_moving; // while things are dragged: as they were
    planar::Point m_by;
};

} // namespace bl::ui
