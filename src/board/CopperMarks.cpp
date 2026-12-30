#include "board/CopperMarks.h"

#include "board/AreaEdit.h"
#include "board/BoardDocument.h"
#include "board/LayoutLook.h"

#include <QFontMetricsF>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace bl::board {
namespace {

const QColor kAmber(255, 206, 84), kLine(120, 220, 235);

QPainterPath pathOf(const Window& window, const std::vector<planar::Ring>& rings) {
    QPainterPath path;
    for (const planar::Ring& ring : rings) {
        QPolygonF points;
        points.reserve(static_cast<qsizetype>(ring.size()));
        for (const Point p : ring) {
            const QPointF at = window.pixel(p);
            if (points.isEmpty() || (at - points.constLast()).manhattanLength() >= 0.5) { // arcs have more points than pixels
                points << at;
            }
        }
        path.addPolygon(points);
        path.closeSubpath();
    }
    return path;
}

} // namespace

void paintTag(QPainter& p, const Window& window, QPointF at, const QString& text, const QColor& colour) {
    p.save();
    QFont font = p.font();
    font.setPixelSize(13);
    p.setFont(font);
    const QFontMetricsF size(font);
    QRectF box(0, 0, size.horizontalAdvance(text) + 12, size.height() + 6);
    const QRectF view = window.view.adjusted(8, 8, -8, -8);
    box.moveCenter(at - QPointF(0, 0.5 * box.height() + 8));
    box.moveLeft(std::clamp(box.left(), view.left(), std::max(view.left(), view.right() - box.width())));
    box.moveTop(std::clamp(box.top(), view.top(), std::max(view.top(), view.bottom() - box.height())));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(20, 26, 34, 225));
    p.drawRoundedRect(box, 4, 4);
    p.setPen(colour);
    p.drawText(box, Qt::AlignCenter, text);
    p.restore();
}

void paint(QPainter& p, const Window& window, const AreaDraft& draft) {
    p.save();
    QPainterPath path = pathOf(window, draft.rings);
    p.setPen(QPen(kLine, 1.8));
    p.setBrush(QColor(kLine.red(), kLine.green(), kLine.blue(), 40));
    p.drawPath(path);
    p.setBrush(Qt::NoBrush);
    if (!draft.way.empty()) {
        QPolygonF way;
        for (const Point point : draft.way) way << window.pixel(point);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(kLine.red(), kLine.green(), kLine.blue(), 40));
        p.drawPolygon(way);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(kLine, 1.8));
        p.drawPolyline(way);
        p.setPen(QPen(kLine, 1.2, Qt::DashLine)); // the side that would close it
        p.drawLine(way.constLast(), way.constFirst());
    }
    p.setPen(QPen(QColor(20, 26, 34), 1.0));
    p.setBrush(QColor(kLine.red(), kLine.green(), kLine.blue(), 170));
    for (const Point point : draft.middles) {
        p.drawEllipse(window.pixel(point), 3.5, 3.5);
    }
    p.setBrush(kLine);
    for (const Point point : draft.corners) {
        p.drawRect(QRectF(window.pixel(point) - QPointF(4, 4), QSizeF(8, 8)));
    }
    if (draft.held) {
        p.setBrush(kAmber);
        p.drawRect(QRectF(window.pixel(*draft.held) - QPointF(5, 5), QSizeF(10, 10)));
    }
    if (draft.at && !draft.text.isEmpty()) {
        paintTag(p, window, window.pixel(*draft.at), draft.text, kLine);
    }
    p.restore();
}

void CopperMarks::follow(const Design& now) {
    const auto& areas = now.layout.areas;
    m_boundaries.removeIf([&](const auto& boundary) { return !areas.contains(boundary.key()); });
    if (m_shape != now.form.shape) {
        m_shape = now.form.shape;
        m_boundaries.removeIf([](const auto& boundary) { return boundary->of.fromEdge.has_value(); });
    }
    for (const CopperArea& area : areas) {
        if (const auto there = m_boundaries.constFind(area.id); there != m_boundaries.cend() && there->of == area) {
            continue;
        }
        Boundary boundary{area, {}};
        if (area.fromEdge) {
            boundary.rings = boundaryOf(area, boardOf(now)).rings();
        } else {
            for (const Contour& contour : QList<Contour>{area.outline} + area.cuts) boundary.rings.push_back(along(contour));
        }
        m_boundaries.insert(area.id, std::move(boundary));
    }
}

QString troubleOf(const BoardDocument& document, const CopperArea& area, bool filling) {
    const CopperFill& copper = document.copper();
    const auto state = copper.stateOf(area.id);
    if (state != CopperFill::State::Filled) {
        const Filling* filled = copper.fillingOf(area.id);
        if (copper.isKnown() && filled && filled->from.isEmpty()) {
            return QObject::tr("cannot be filled");
        }
        return filling ? QObject::tr("being filled") : state == CopperFill::State::NotFilled ? QObject::tr("not filled") : QObject::tr("out of date");
    }
    return copper.fillingOf(area.id)->copper.empty() ? QObject::tr("nothing stays of it") : QString();
}

void CopperMarks::paint(QPainter& p, const Window& window, const BoardDocument& document, const Look& look) const {
    const CopperFill& copper = document.copper();
    if (document.previewing()) {
        return; // what is dragged is the thing to look at, and the copper waits for the end of that
    }
    // Filling by itself is told only when it takes its time: a tag that flashes at every edit says nothing.
    const bool soon = copper.isBusy() && !filling;
    p.save();
    const QRectF view = window.view;
    std::vector<std::pair<QPointF, QString>> tags;
    for (const CopperArea& area : document.design().layout.areas) {
        const auto layer = std::ranges::find(look.layers, sceneLayer(area.layer), &LayerLook::layer);
        const auto boundary = m_boundaries.constFind(area.id);
        if (layer == look.layers.end() || !layer->visible || boundary == m_boundaries.cend()) {
            continue;
        }
        const Filling* filled = copper.fillingOf(area.id);
        if (const QString trouble = troubleOf(document, area, filling); !trouble.isEmpty() && !soon) {
            const QPainterPath path = pathOf(window, boundary->rings);
            QPen pen(kAmber, 1.8, Qt::CustomDashLine);
            pen.setDashPattern({5, 4});
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            const QRectF box = path.boundingRect().intersected(view);
            if (!box.isEmpty()) {
                tags.emplace_back(QPointF(box.center().x(), box.top() + 44), QStringLiteral("%1: %2").arg(nameOf(document.design(), area), trouble));
            }
        }
        if (filled && copper.stateOf(area.id) == CopperFill::State::Filled) {
            p.setBrush(Qt::NoBrush);
            for (const WeakPad& weak : filled->weak) {
                const QPointF at = window.pixel(weak.at);
                if (!view.contains(at)) {
                    continue;
                }
                p.setPen(QPen(QColor(20, 26, 34), 4.5));
                p.drawEllipse(at, 11, 11);
                p.setPen(QPen(kAmber, 2.2));
                p.drawEllipse(at, 11, 11);
            }
        }
    }
    std::ranges::sort(tags, {}, [](const auto& tag) { return std::pair(tag.first.y(), tag.first.x()); });
    double last = -1e9;
    for (auto& [at, text] : tags) { // one below the other
        at.setY(std::max(at.y(), last + 28));
        last = at.y();
        paintTag(p, window, at, text, kAmber);
    }
    p.restore();
}

} // namespace bl::board
