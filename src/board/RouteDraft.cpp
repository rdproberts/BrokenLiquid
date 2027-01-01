#include "board/RouteDraft.h"

#include <QLineF>

#include <algorithm>

namespace bl::board {

void paint(QPainter& p, const Window& window, const RouteDraft& draft, const QColor& alarm) {
    const QColor line(120, 220, 235), amber(255, 206, 84);
    const double scale = QLineF(window.pixel({0, 0}), window.pixel({planar::kPerMm, 0})).length() / double(planar::kPerMm); // pixels to the nanometre
    const auto colour = [&](bool broken) { return draft.refused || broken ? alarm : line; };
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    for (const Track& t : draft.tracks) {
        QPolygonF way;
        for (const Point at : along(t))
            way << window.pixel(at);
        p.setPen(QPen(colour(t.overrideRule), std::max(1.5, double(t.width) * scale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(way);
    }
    for (const Via& v : draft.vias) {
        const double radius = double(v.size + v.hole) * scale / 4.0; // the middle of the ring
        p.setPen(QPen(colour(v.overrideRule), std::max(1.5, double(v.size - v.hole) * scale / 2.0)));
        p.drawEllipse(window.pixel(v.at), radius, radius);
    }
    if (draft.end) {
        const QPointF end = window.pixel(*draft.end);
        if (draft.towards && *draft.towards != *draft.end) {
            p.setPen(QPen(amber, 1.5, Qt::DashLine));
            p.drawLine(end, window.pixel(*draft.towards));
        }
        p.setPen(QPen(QColor(20, 26, 34), 3.5));
        p.drawEllipse(end, 5.0, 5.0);
        p.setPen(QPen(draft.refused ? alarm : QColor(255, 255, 255), 1.8));
        p.drawEllipse(end, 5.0, 5.0);
        if (!draft.text.isEmpty())
            paintTag(p, window, end, draft.text, draft.refused ? alarm : line);
    }
    p.restore();
}

} // namespace bl::board
