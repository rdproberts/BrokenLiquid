#include "board/ScenePicture.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {

// From the middle of the picture: doubles then have digits enough at any zoom.
class Brush {
public:
    Brush(QPainter& p, const Camera& camera, QSize pixels) : m_p(p), m_camera(camera), m_middle(0.5 * pixels.width(), 0.5 * pixels.height()) {}

    void draw(const Figure& figure, const QColor& colour) const {
        if (const auto* s = std::get_if<Stroke>(&figure)) {
            pen(colour, s->width);
            const QPointF a = at(s->from), b = at(s->to);
            if (a == b) {
                m_p.drawPoint(a);
            } else {
                m_p.drawLine(a, b);
            }
        } else if (const auto* b = std::get_if<Bend>(&figure)) {
            pen(colour, b->width);
            const QPointF way = at(b->start) - at(b->centre);
            const double r = std::hypot(way.x(), way.y()), turn = 180.0 / std::numbers::pi;
            const double sweep = std::clamp(b->sweep * turn, -360.0, 360.0) * (m_camera.mirrored ? -1.0 : 1.0);
            QPainterPath path;
            path.arcMoveTo(box(at(b->centre), r, r), -std::atan2(way.y(), way.x()) * turn);
            path.arcTo(box(at(b->centre), r, r), -std::atan2(way.y(), way.x()) * turn, sweep);
            m_p.drawPath(path);
        } else if (const auto* r = std::get_if<Rounded>(&figure)) {
            m_p.setPen(Qt::NoPen);
            m_p.setBrush(colour);
            m_p.save();
            m_p.translate(at(r->centre));
            m_p.rotate((m_camera.mirrored ? r->angle : -r->angle) * 180.0 / std::numbers::pi);
            const double corner = scaled(r->corner);
            m_p.drawRoundedRect(box({}, std::max(0.5, 0.5 * scaled(r->size.x)), std::max(0.5, 0.5 * scaled(r->size.y))), corner, corner);
            m_p.restore();
        } else {
            QPainterPath path; // odd-even as it is
            for (const auto& ring : std::get<Filled>(figure).rings) {
                QPolygonF polygon;
                for (const Point p : ring) {
                    polygon << at(p);
                }
                polygon << polygon.front();
                path.addPolygon(polygon);
            }
            pen(colour, 0);
            m_p.setBrush(colour);
            m_p.drawPath(path);
        }
    }

private:
    double scaled(Length length) const { return planar::toMm(length) * m_camera.pixelsPerMm; }
    QPointF at(Point p) const {
        const double x = (planar::toMm(p.x) - m_camera.centre.x()) * m_camera.pixelsPerMm;
        return m_middle + QPointF(m_camera.mirrored ? -x : x, (m_camera.centre.y() - planar::toMm(p.y)) * m_camera.pixelsPerMm);
    }
    static QRectF box(QPointF middle, double x, double y) { return {middle - QPointF(x, y), middle + QPointF(x, y)}; }
    void pen(const QColor& colour, Length width) const {
        m_p.setPen(QPen(colour, std::max(1.0, scaled(width)), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        m_p.setBrush(Qt::NoBrush);
    }

    QPainter& m_p;
    const Camera& m_camera;
    QPointF m_middle;
};

} // namespace

QImage pictureOf(const Scene& scene, const Look& look, const Camera& camera, QSize pixels) {
    QImage out(pixels, QImage::Format_ARGB32_Premultiplied);
    out.fill(look.background);
    if (pixels.isEmpty() || !(camera.pixelsPerMm > 0.0)) {
        return out;
    }
    const auto length = [](double mm) { return planar::fromMm(std::clamp(mm, -1000.0, 1000.0)); };
    const double x = 0.5 * pixels.width() / camera.pixelsPerMm, y = 0.5 * pixels.height() / camera.pixelsPerMm;
    const Bounds sight{{length(camera.centre.x() - x), length(camera.centre.y() - y)}, {length(camera.centre.x() + x), length(camera.centre.y() + y)}};
    std::map<int, std::array<std::vector<int>, 8>> layers; // by their marks
    for (const int number : scene.meeting(sight)) {
        layers[scene.shape(number).layer][static_cast<size_t>(scene.marksOf(number))].push_back(number);
    }
    // Each layer by itself first, so that what overlaps on it does not show through itself.
    QImage sheet(pixels, QImage::Format_ARGB32_Premultiplied);
    QPainter to(&out);
    for (const LayerPaint& paint : scene.backToFront(look)) {
        const auto shapes = layers.find(paint.layer);
        if (shapes == layers.end()) {
            continue;
        }
        for (const bool marked : {false, true}) {
            const auto from = shapes->second.begin() + (marked ? 1 : 0), until = marked ? shapes->second.end() : from + 1;
            if (std::all_of(from, until, [](const auto& some) { return some.empty(); })) {
                continue;
            }
            sheet.fill(Qt::transparent);
            QPainter painter(&sheet);
            painter.setRenderHint(QPainter::Antialiasing);
            const Brush brush(painter, camera, pixels);
            for (auto some = from; some != until; ++some) {
                const QColor colour = look.marked(paint.colour, static_cast<int>(some - shapes->second.begin()));
                for (const int number : *some) {
                    brush.draw(scene.shape(number).figure, colour);
                }
            }
            painter.end();
            to.setOpacity(marked ? 1.0 : paint.opacity);
            to.drawImage(0, 0, sheet);
        }
    }
    return out;
}

} // namespace bl::board
