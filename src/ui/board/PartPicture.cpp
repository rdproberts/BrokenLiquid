#include "ui/board/PartPicture.h"

#include "board/BodyModel.h"
#include "board/PackageForm.h"
#include "doc/Rendering.h"
#include "drawing/Output.h"
#include "kernel/Thumbnail.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

using namespace board;

QPainterPath pathOf(const planar::Area& area) {
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    for (const planar::Ring& ring : area.rings()) {
        QPolygonF points;
        for (const Point& p : ring) {
            points << QPointF(planar::toMm(p.x), planar::toMm(p.y));
        }
        path.addPolygon(points);
        path.closeSubpath();
    }
    return path;
}

// Millimetres with y upwards, `what` in the middle of `box`.
double fit(QPainter& painter, const QRectF& box, const QRectF& what, double most) {
    const double scale = std::min({box.width() / std::max(what.width(), 0.01), box.height() / std::max(what.height(), 0.01), most});
    painter.translate(box.center());
    painter.scale(scale, -scale);
    painter.translate(-what.center());
    return scale;
}

} // namespace

void paintSymbol(QPainter& painter, const QRectF& box, const electrical::Symbol& symbol, electrical::SymbolStyle style, const QColor& ink) {
    // In rows, about as wide as they are high.
    const int units = static_cast<int>(symbol.units.size());
    const int columns = std::max(1, static_cast<int>(std::ceil(std::sqrt(units * box.width() / std::max(box.height(), 1.0)) - 1e-9)));
    double width = 0.0, height = 0.0;
    for (const electrical::SymbolUnit& unit : symbol.units) {
        const drawing::Box2 b = electrical::boxOf(unit, style);
        width = std::max(width, b.width() + 5.0);
        height = std::max(height, b.height() + 5.0);
    }
    std::vector<drawing::Item> all;
    for (int i = 0; i < units; ++i) {
        const drawing::Box2 b = electrical::boxOf(symbol.units[i], style);
        const drawing::P2 middle = b.middle();
        const Point at{planar::fromMm((i % columns) * width - middle.x), planar::fromMm(-(i / columns) * height - middle.y)};
        const QHash<QString, QString> texts{{QStringLiteral("reference"), symbol.prefix.isEmpty() ? QString() : symbol.prefix + QLatin1Char('?')}};
        std::ranges::move(electrical::itemsOf(symbol, i + 1, style, {at}, texts), std::back_inserter(all));
    }
    const int across = std::min(units, columns), rows = (units + columns - 1) / columns;
    painter.save();
    const double scale = fit(painter, box, {-0.5 * width, -(rows - 0.5) * height, across * width, rows * height}, 9.0);
    drawing::PaintOptions options;
    options.ink = ink;
    options.minWidth = 1.2 / scale;
    drawing::paint(painter, all, options);
    painter.restore();
}

void paintFootprint(QPainter& painter, const QRectF& box, const Footprint& footprint) {
    QPainterPath copper, holes, print;
    for (const Pad& pad : footprint.pads) {
        if (!pad.bottom) {
            copper.addPath(pathOf(copperOf(pad)));
        }
        holes.addPath(pathOf(holeOf(pad)));
    }
    for (const Print& p : footprint.prints) {
        if (p.layer == Layer{LayerKind::Silkscreen} && !std::holds_alternative<PrintText>(p.shape)) {
            print.addPath(pathOf(areaOf(p)));
        }
    }
    QPolygonF room;
    for (const Point& p : footprint.courtyard) {
        room << QPointF(planar::toMm(p.x), planar::toMm(p.y));
    }
    QRectF all = copper.boundingRect() | holes.boundingRect() | print.boundingRect() | room.boundingRect();
    const double margin = 0.06 * std::max(all.width(), all.height());
    all.adjust(-margin, -margin, margin, margin);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(24, 66, 67));
    painter.drawRoundedRect(box, 6, 6);
    const double scale = fit(painter, box, all, 200.0);
    painter.setPen(QPen(QColor(219, 247, 244, 90), 1.0 / scale, Qt::DashLine));
    painter.setBrush(Qt::NoBrush);
    painter.drawPolygon(room);
    painter.setPen(Qt::NoPen);
    painter.fillPath(print, QColor(219, 247, 244));
    painter.fillPath(copper, QColor(255, 167, 83));
    painter.fillPath(holes, QColor(12, 33, 34));
    // The numbers, where there is room for them.
    for (const Pad& pad : footprint.pads) {
        const QRectF on = pathOf(copperOf(pad)).boundingRect();
        const double letters = std::max<double>(1.0, pad.number.size());
        const double size = std::min({0.7 * on.height() * scale, 1.5 * on.width() * scale / letters, 15.0});
        if (pad.number.isEmpty() || size < 6.0) {
            continue;
        }
        painter.save();
        painter.translate(on.center());
        painter.scale(1.0 / scale, -1.0 / scale);
        QFont font = painter.font();
        font.setPixelSize(static_cast<int>(size));
        painter.setFont(font);
        painter.setPen(pad.hole ? QColor(219, 247, 244) : QColor(40, 24, 8));
        painter.drawText(QRectF(-100, -20, 200, 40), Qt::AlignCenter, pad.number);
        painter.restore();
    }
    painter.restore();
}

QImage bodyPicture(const WholePart& whole, const QString& footprint, int size) {
    const FootprintChoice* choice = whole.part.choice(footprint);
    if (!choice || size <= 0) {
        return {};
    }
    std::vector<kernel::ThumbnailItem> items;
    try {
        if (choice->package) {
            const auto colors = doc::packageColors();
            for (kernel::PackageBody::Piece& piece : kernel::packageBody(formOf(*choice->package, BodySize::Usual)).pieces) {
                kernel::ThumbnailItem& item = items.emplace_back();
                item.shape = std::move(piece.solid);
                const kernel::Rgb& c = colors[static_cast<std::size_t>(piece.material)];
                item.color = {c[0], c[1], c[2]};
            }
        } else if (const auto model = whole.models.constFind(choice->model); model != whole.models.cend()) {
            for (const ModelPiece& piece : modelPieces(choice->model, *model)) {
                kernel::ThumbnailItem& item = items.emplace_back();
                item.shape = piece.shape;
                item.color = piece.colors.all.value_or(item.color);
                item.faces = piece.colors.faces;
            }
        }
        if (const auto drawn = whole.footprints.value(footprint)) { // as it stands on the board
            const TopLoc_Location place(board::poseOf(drawn->body));
            for (auto& item : items) {
                item.shape.Move(place);
                for (auto& face : item.faces) {
                    face.first.Move(place);
                }
            }
        }
        const std::vector<std::uint8_t> pixels = kernel::drawThumbnail(items, size, {.eye = {-0.6, -1.0, 0.8}, .up = {0, 0, 1}});
        return pixels.empty() ? QImage() : QImage(pixels.data(), size, size, 4 * size, QImage::Format_RGBA8888).copy();
    } catch (const std::exception&) {
        return {};
    }
}

} // namespace bl::ui
