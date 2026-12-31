#pragma once

#include "board/FootprintEdit.h"
#include "ui/electrical/CanvasPage.h"

#include <QCoreApplication>
#include <QPainter>
#include <cmath>

namespace bl::ui {

// The same scene and picking as the board layout, with separate mask and paste
// layers so that a small or missing opening can be inspected on its own.
class FootprintPage final : public SheetOwner, public SheetTool {
    Q_DECLARE_TR_FUNCTIONS(FootprintPage)
public:
    explicit FootprintPage(const board::FootprintEdit& edit) : m_edit(edit) {
        m_look.layers = {{Holes, QColor("#111924")},    {Ink, QColor("#ffffff")},
                         {Boundary, QColor("#91a3ed")}, {Paste, QColor("#dce4ed"), .48},
                         {Copper, QColor("#e3993c")},   {Mask, QColor("#47c6ad")}};
    }
    enum Layer { Holes, Ink, Boundary, Paste, Copper, Mask };
    QStringList pageNames() const override { return {tr("Footprint")}; }
    int pageIndex() const override { return 0; }
    void activatePage(int) override {}
    SheetPage page() const override { return {}; }
    BoardUnder board() override { return {&m_scene, &m_look}; }
    QList<QUuid> pads, prints;
    std::function<void(planar::Point)> place;
    std::function<void(QList<int> pads, QList<int> prints, planar::Point by)> move;
    std::function<void(QString)> position;
    QList<planar::Point> vertices;
    double grid = .1;

    QList<int> selected(const QList<QUuid>& ids) const { return placesIn(pads, ids); }
    QList<int> selectedPrints(const QList<QUuid>& ids) const { return placesIn(prints, ids); }
    static QList<int> placesIn(const QList<QUuid>& all, const QList<QUuid>& ids) {
        QList<int> indices;
        for (const auto& id : ids) {
            const int i = int(all.indexOf(id));
            if (i >= 0)
                indices << i;
        }
        return indices;
    }

    void showOnly(int layer) {
        for (auto& l : m_look.layers)
            l.visible = layer < 0 || l.layer == layer;
        m_solo = layer;
    }

    void rebuild() {
        using namespace board;
        const auto& d = m_edit.drawing();
        m_scene.clear();
        auto resize = [](auto& ids, qsizetype count) {
            while (ids.size() < count)
                ids << QUuid::createUuid();
            ids.resize(count);
        };
        resize(pads, d.pads.size());
        resize(prints, d.prints.size());
        auto fill = [&](QUuid id, int layer, const planar::Area& a) {
            if (!a.empty())
                m_scene.add({id, {}, layer, Filled{a.rings()}});
        };
        for (int i = 0; i < pads.size(); ++i) {
            const auto& p = d.pads[i];
            fill(pads[i], Copper, copperOf(p));
            fill(pads[i], Mask, padOpening(p, LayerKind::Mask));
            fill(pads[i], Paste, padOpening(p, LayerKind::Paste));
            if (p.hole)
                fill(pads[i], Holes, holeOf(p));
        }
        for (int i = 0; i < prints.size(); ++i) {
            const auto& p = d.prints[i];
            const int layer = printLayer(p.layer.kind);
            if (std::holds_alternative<PrintText>(p.shape))
                continue;
            fill(prints[i], layer, areaOf(p));
        }
        for (int i = 0; i < d.courtyard.size(); ++i) {
            m_scene.add(
                {{}, {}, Boundary, Stroke{d.courtyard[i], d.courtyard[(i + 1) % d.courtyard.size()], 30000}});
        }
    }

    void sheetMoved(const SheetHit& hit) override {
        const auto p = snapAt(hit.at);
        position(tr("X %1    Y %2 mm").arg(planar::toMm(p.x)).arg(planar::toMm(p.y)));
    }
    void sheetClicked(const SheetHit& hit) override { place(snapAt(hit.at)); }
    void previewMove(const QList<QUuid>& ids, const SheetHit&, drawing::P2 delta) override {
        m_drag = selected(ids);
        m_dragPrints = selectedPrints(ids);
        m_shift = snapAt(delta);
    }
    void finishMove(const QList<QUuid>&, const SheetHit&, bool keep) override {
        const auto indices = m_drag, drawn = m_dragPrints;
        const auto by = m_shift;
        m_drag.clear();
        m_dragPrints.clear();
        m_shift = {};
        if (keep && by != planar::Point{})
            move(indices, drawn, by);
    }
    void nudge(const QList<QUuid>& ids, drawing::P2 delta) override { move(selected(ids), selectedPrints(ids), snapAt(delta)); }

    void paintOver(QPainter& p, const SheetWindow& w) const override {
        using namespace board;
        const auto point = [&](Point v) { return w.pixel({planar::toMm(v.x), planar::toMm(v.y)}); };
        const auto& d = m_edit.drawing();
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor("#85b2cf"));
        const auto o = point({});
        p.drawLine(o - QPointF(7, 0), o + QPointF(7, 0));
        p.drawLine(o - QPointF(0, 7), o + QPointF(0, 7));
        for (int i = 0; i < d.pads.size(); ++i) {
            const auto& pad = d.pads[i];
            const bool moving = m_drag.contains(i);
            const auto at = point(pad.at + (moving ? m_shift : Point{}));
            if (moving) {
                p.setPen(Qt::yellow);
                p.drawEllipse(at, 8, 8);
            }
            if (m_solo >= 0 && m_solo != Copper)
                continue;
            const QRectF box(at - QPointF(36, 11), QSizeF(72, 22));
            p.setPen(Qt::black);
            p.drawText(box.translated(1, 1), Qt::AlignCenter, pad.number);
            p.setPen(Qt::white);
            p.drawText(box, Qt::AlignCenter, pad.number);
        }
        for (int i : m_dragPrints) {
            const auto box = areaOf(d.prints[i]).bounds();
            const QPolygonF frame{point(box.low + m_shift), point(Point{box.high.x, box.low.y} + m_shift), point(box.high + m_shift),
                                  point(Point{box.low.x, box.high.y} + m_shift)};
            p.setPen(Qt::yellow);
            p.drawPolygon(frame);
        }
        for (const auto& item : d.prints) {
            if (m_solo >= 0 && m_solo != printLayer(item.layer.kind))
                continue;
            if (const auto* t = std::get_if<PrintText>(&item.shape)) {
                p.save();
                p.translate(point(t->at));
                p.rotate(-t->angle);
                auto font = p.font();
                font.setPixelSize(std::clamp(int(planar::toMm(t->height) * w.scale), 1, 500));
                p.setFont(font);
                p.setPen(Qt::white);
                p.drawText(QRectF(-5000, -1000, 10000, 2000), Qt::AlignCenter, t->text);
                p.restore();
            }
        }
        if (m_solo < 0 || m_solo == Boundary) {
            const auto& b = d.body;
            p.save();
            p.translate(w.pixel({b.offset[0], b.offset[1]}));
            p.rotate(-b.turn[2]);
            p.setPen(QPen(QColor("#31ded1"), 2));
            p.drawLine(QPoint(0, 0), QPoint(17, 0));
            p.drawLine(QPoint(0, 0), QPoint(0, -10));
            p.restore();
        }
        p.setPen(QPen(Qt::yellow, 2));
        for (int i = 0; i < vertices.size(); ++i) {
            p.drawEllipse(point(vertices[i]), 3, 3);
            if (i)
                p.drawLine(point(vertices[i - 1]), point(vertices[i]));
        }
        p.restore();
    }

private:
    static int printLayer(board::LayerKind kind) {
        switch (kind) {
        case board::LayerKind::Mask:
            return FootprintPage::Mask;
        case board::LayerKind::Paste:
            return FootprintPage::Paste;
        case board::LayerKind::Copper:
            return FootprintPage::Copper;
        case board::LayerKind::Courtyard:
            return Boundary;
        default:
            return Ink;
        }
    }
    planar::Point snapAt(drawing::P2 at) const {
        auto coord = [&](double v) { return planar::fromMm(grid > 0 ? std::round(v / grid) * grid : v); };
        return {coord(at.x), coord(at.y)};
    }
    const board::FootprintEdit& m_edit;
    board::Scene m_scene;
    board::Look m_look;
    int m_solo = -1;
    QList<int> m_drag, m_dragPrints;
    planar::Point m_shift;
};
} // namespace bl::ui
