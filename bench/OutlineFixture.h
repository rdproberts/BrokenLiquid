#pragma once

// A crowded board whose outline is a sketch with round corners, cut-outs, slots and holes, for moving its edge.

#include "bench/LayoutFixture.h"
#include "board/BoardDocument.h"
#include "board/FormEdit.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"

namespace bl::bench {

struct OutlineBoard {
    board::BoardDocument document{QStringLiteral("Board"), board::Design()};
    sketch::Id width = 0; // the dimension across it
    planar::Point low, high; // of its edge

    // Everything stands between x = 8 mm and `right`, in rows 12 mm apart.
    OutlineBoard(int parts, int tracks) {
        board::Design design = boardOf(parts);
        route(design, tracks);
        planar::Bounds all;
        for (const board::Placement& p : design.layout.placements) {
            all.add(p.place.at);
        }
        constexpr planar::Length mm = planar::kPerMm;
        const planar::Length edge = 14 * mm;
        document.transact(QStringLiteral("Layout"), [&](board::Design& now) {
            now = std::move(design);
            return true;
        });
        const planar::Point size = all.high - all.low + planar::Point{2 * edge, 2 * edge};
        low = {}, high = size;
        document.transact(QStringLiteral("Move"), [&](board::Design& now) { // its corner at the origin
            const planar::Point by = planar::Point{edge, edge} - all.low;
            for (const board::Placement* p : now.layout.placements.sorted()) {
                now.layout.placements.edit(p->id, [&](board::Placement& x) { x.place.at = x.place.at + by; });
            }
            for (const board::Track* t : now.layout.tracks.sorted()) {
                now.layout.tracks.edit(t->id, [&](board::Track& x) { x.from = x.from + by, x.to = x.to + by; });
            }
            for (const board::Via* v : now.layout.vias.sorted()) {
                now.layout.vias.edit(v->id, [&](board::Via& x) { x.at = x.at + by; });
            }
            return true;
        });
        sketch::Sketch s = board::rectangleOf({.width = size.x, .height = size.y, .radius = 4 * mm});
        const double w = planar::toMm(size.x), h = planar::toMm(size.y);
        for (const sketch::Constraint& c : s.constraints()) {
            if (c.type == sketch::ConstraintType::Distance && std::abs(c.value - w) < 1e-9 && width == 0) {
                width = c.id;
            }
        }
        for (int i = 0; i < 12; ++i) { // along the lower and the upper edge, clear of the parts
            const double x = 12.0 + (w - 40.0) * i / 12.0;
            s.addCircle(x, 3.0, 0.8);
            sketch::addSlot(s, {x, h - 3.0}, {x + 2.0, h - 3.0}, 0.6);
        }
        document.form(); // the window has it as well
        QString why;
        board::startForm(document, QStringLiteral("Outline"), {.sketch = std::make_shared<sketch::Sketch>(std::move(s))}, &why);
    }

    bool moveEdge(double by) { // the right one, by the dimension; the number of what is outside is worked out too
        const QUuid outline = document.design().form.outline;
        const bool moved = document.form().transact(QStringLiteral("Width"), [&](doc::PartModel& m) {
            sketch::Sketch& s = m.sketch(outline)->sketch;
            s.constraint(width)->value += by;
            sketch::solve(s);
            return true;
        });
        high.x += planar::fromMm(by);
        document.outside();
        return moved;
    }

    // As one would look it up by hand: everything else is far from the other edges.
    bool right() const {
        const board::Design& d = document.design();
        if (!d.form.shape || !d.form.shape->faults.isEmpty() || d.form.shape->holes.size() != 28) {
            return false;
        }
        const QSet<QUuid>& outside = document.outside();
        const planar::Length slack = 2'000; // where a hair decides, either is right
        for (const board::Track& t : d.layout.tracks) {
            const planar::Length over = std::max(t.from.x, t.to.x) + t.width / 2 - high.x;
            if (std::abs(over) > slack && outside.contains(t.id) != (over > 0)) {
                return false;
            }
        }
        for (const board::Via& v : d.layout.vias) {
            const planar::Length over = v.at.x + v.size / 2 - high.x;
            if (std::abs(over) > slack && outside.contains(v.id) != (over > 0)) {
                return false;
            }
        }
        return true;
    }
};

} // namespace bl::bench
