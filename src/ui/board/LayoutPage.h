#pragma once

// The layout of a board for the canvas: what is shown, what can be selected, and what lights up with it. Usable without a
// window.

#include "board/BoardDocument.h"
#include "board/Chosen.h"
#include "board/CopperFill.h"
#include "board/CopperMarks.h"
#include "board/LayoutEdit.h"
#include "board/LayoutScene.h"
#include "board/Lengths.h"
#include "board/RouteDraft.h"
#include "ui/board/LayoutMarks.h"
#include "ui/electrical/CanvasPage.h"

#include <QCoreApplication>
#include <QFontMetricsF>
#include <QPointer>

#include <algorithm>
#include <cmath>

namespace bl::ui {

class LayoutPage : public SheetOwner {
    Q_DECLARE_TR_FUNCTIONS(LayoutPage)
public:
    explicit LayoutPage(board::BoardDocument* document) : m_document(document), m_look(board::lookOf(document->design().layout.stack)) {}

    board::BoardDocument* document() const { return m_document; }
    const board::LayoutScene& layout() const { return m_layout; }
    const board::Look& look() const { return m_look; }

    // Takes over how the design is now. The number of shapes that are sent again.
    std::size_t follow() {
        const board::Design& now = m_document->design();
        const bool layers = m_layout.design().layout.stack != now.layout.stack;
        std::size_t count = m_layout.follow(now);
        for (const board::CopperArea& area : now.layout.areas) {
            if (const board::Filling* filling = m_document->copper().fillingOf(area.id)) {
                count += m_layout.setCopper(area.id, filling->copper);
            }
        }
        count += m_layout.setOpen(m_document->continuity().open());
        if (layers) {
            m_look = board::lookOf(now.layout.stack, m_look);
        }
        m_look.gridAt = snapping.origin = now.layout.origin;
        m_marks.follow(*m_document, m_layout.parts());
        copper.follow(now);
        return count;
    }
    template <class F> void changeLook(F&& change) { change(m_look); }

    struct Measure {
        planar::Point from, to;
    };
    std::optional<Measure> measure; // drawn with its length
    std::optional<board::AreaDraft> draft; // likewise
    std::optional<board::RouteDraft> route; // what is drawn or dragged
    std::vector<planar::Point> rings;      // round pads that a dialog speaks of
    std::vector<planar::Point> found;      // by a check of the files for a factory
    std::vector<planar::Point> pins;       // that are chosen
    board::CopperMarks copper;             // which areas are out of date
    QColor alarm{255, 92, 72};             // round what is wrong or not on the board

    // Lights up the nets of what is selected, or this one. Nothing is lit when they have none.
    void light(const QList<QUuid>& selected, const QUuid& net = {}) {
        QSet<QUuid> nets = net.isNull() ? board::netsOf(m_document->design().layout, {selected.begin(), selected.end()}) : QSet<QUuid>{net};
        m_layout.scene().mark(board::Lit, nets);
    }
    void lightUp(const board::LayoutShows& shows) {
        m_layout.scene().mark(board::Lit, shows.lit);
        pins = shows.pads;
    }

    board::BoardUnit unit() const { return m_document->units().system == UnitSystem::Inch ? board::BoardUnit::Mil : board::BoardUnit::Millimetre; }
    QString placeText(planar::Point at) const { // counted from the origin
        const planar::Point p = at - m_document->design().layout.origin;
        return tr("X %1   Y %2").arg(board::shown(p.x, unit(), false), board::shown(p.y, unit()));
    }
    QString lengthText(const Measure& m) const {
        const planar::Point way = m.to - m.from;
        const auto length = planar::Length(std::llround(std::hypot(static_cast<double>(way.x), static_cast<double>(way.y))));
        return tr("%1   (X %2, Y %3)").arg(board::shown(length, unit()), board::shown(way.x, unit(), false), board::shown(way.y, unit(), false));
    }
    board::Snapped snappedAt(planar::Point at, double reach) const { return m_layout.snap(at, planar::fromMm(reach), m_look, snapping); }

    QStringList pageNames() const override { return {tr("Layout")}; }
    int pageIndex() const override { return 0; }
    void activatePage(int) override {}
    bool available() const override { return !m_document.isNull(); }
    SheetPage page() const override { return {}; }
    BoardUnder board() override { return {&m_layout.scene(), &m_look}; }

    // Moving parts is not made yet. Copper is moved by the tools for it.
    bool movable() const override { return false; }
    void previewMove(const QList<QUuid>&, const SheetHit&, drawing::P2) override {}
    void finishMove(const QList<QUuid>&, const SheetHit&, bool) override {}
    void nudge(const QList<QUuid>&, drawing::P2) override {}

    bool pickable(const QUuid& id) const override {
        const auto kind = m_layout.kindOf(id);
        return kind && filter.allows(*kind);
    }
    QList<QUuid> chosen(const QList<QUuid>& ids) const override {
        QList<QUuid> out;
        std::ranges::copy_if(ids, std::back_inserter(out), [this](const QUuid& id) { return pickable(id); });
        return out;
    }
    void clicked(const SheetHit& hit, double reach) override { // a pad lights up its net
        if (!hit.annotation.isNull() && m_layout.kindOf(hit.annotation) == board::LayoutKind::Part) {
            light({}, m_layout.netAt(hit.annotation, pointOf(hit.at), planar::fromMm(reach), m_look));
        }
    }
    std::optional<drawing::P2> snap(drawing::P2 at, double reach) const override {
        const planar::Point p = snappedAt(pointOf(at), reach).at;
        return drawing::P2{planar::toMm(p.x), planar::toMm(p.y)};
    }

    void paintOver(QPainter& p, const SheetWindow& window) const override {
        p.save();
        const auto pixel = [&](planar::Point at) { return window.pixel({planar::toMm(at.x), planar::toMm(at.y)}); };
        planar::Bounds seen;
        seen.add(pointOf({window.seen.x0, window.seen.y0}));
        seen.add(pointOf({window.seen.x1, window.seen.y1}));
        QFont font = p.font();
        font.setPixelSize(100);
        const double capital = QFontMetricsF(font).capHeight() / 100.0;
        for (const board::CopperName& name : m_layout.names(seen, m_look, window.scale)) {
            const double height = planar::toMm(name.height) * window.scale;
            font.setPixelSize(std::clamp(static_cast<int>(std::lround(height / capital)), 1, 400));
            const QFontMetricsF size(font);
            p.save();
            p.translate(pixel(name.middle));
            p.rotate(-name.angle);
            p.setFont(font);
            p.setPen(QColor(10, 14, 20));
            p.drawText(QPointF(-0.5 * size.horizontalAdvance(name.text), 0.5 * size.capHeight()), name.text);
            p.restore();
        }
        m_marks.paint(p, window, alarm);
        // Where the coordinates begin.
        const QPointF origin = pixel(m_document->design().layout.origin);
        p.setPen(QPen(QColor(120, 220, 235), 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(origin, 5.0, 5.0);
        p.drawLine(origin - QPointF(10, 0), origin + QPointF(10, 0));
        p.drawLine(origin - QPointF(0, 10), origin + QPointF(0, 10));
        const board::Window whole{QRectF(window.pixel({window.seen.x0, window.seen.y0}), window.pixel({window.seen.x1, window.seen.y1})).normalized(), pixel};
        copper.paint(p, whole, *m_document, m_look);
        if (draft) {
            board::paint(p, whole, *draft);
        }
        if (route) {
            board::paint(p, whole, *route, alarm);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(alarm, 2.0));
        for (const planar::Point& place : found) {
            p.drawEllipse(pixel(place), 6.0, 6.0);
        }
        p.setPen(QPen(board::kChosenPin, 2.5));
        for (const planar::Point& pin : pins) {
            p.drawEllipse(pixel(pin), 10.0, 10.0);
        }
        for (const planar::Point& ring : rings) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(10, 14, 20), 4.0));
            p.drawEllipse(pixel(ring), 9.0, 9.0);
            p.setPen(QPen(QColor(255, 206, 84), 2.2));
            p.drawEllipse(pixel(ring), 9.0, 9.0);
        }
        if (measure) {
            const QPointF a = pixel(measure->from), b = pixel(measure->to);
            const QColor colour(255, 206, 84);
            p.setPen(QPen(colour, 1.6));
            p.drawLine(a, b);
            for (const QPointF end : {a, b}) {
                p.drawEllipse(end, 4.0, 4.0);
            }
            board::paintTag(p, whole, 0.5 * (a + b), lengthText(*measure), colour);
        }
        p.restore();
    }

    board::LayoutFilter filter;
    board::SnapTo snapping;

    static planar::Point pointOf(drawing::P2 p) { return {planar::fromMm(p.x), planar::fromMm(p.y)}; }

private:
    QPointer<board::BoardDocument> m_document;
    board::LayoutScene m_layout;
    board::Look m_look;
    LayoutMarks m_marks;
};

} // namespace bl::ui
