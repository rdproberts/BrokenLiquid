#include "mcp/Picture.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyExchange.h"
#include "doc/Document.h"
#include "doc/PartExchange.h"
#include "drawing/Display.h"
#include "drawing/DrawingDocument.h"
#include "drawing/Output.h"
#include "kernel/Thumbnail.h"

#include <QBuffer>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <exception>
#include <vector>

namespace bl::mcp {
namespace {

kernel::ViewDirection directionOf(const QString& view) {
    if (view == QLatin1String("front")) {
        return {{0, 0, 1}, {0, 1, 0}};
    }
    if (view == QLatin1String("back")) {
        return {{0, 0, -1}, {0, 1, 0}};
    }
    if (view == QLatin1String("top")) {
        return {{0, 1, 0}, {0, 0, -1}};
    }
    if (view == QLatin1String("bottom")) {
        return {{0, -1, 0}, {0, 0, 1}};
    }
    if (view == QLatin1String("right")) {
        return {{1, 0, 0}, {0, 1, 0}};
    }
    if (view == QLatin1String("left")) {
        return {{-1, 0, 0}, {0, 1, 0}};
    }
    return {};
}

QByteArray png(const QImage& image) {
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return data;
}

std::vector<kernel::ThumbnailItem> itemsOf(const doc::DocumentBase& document) {
    std::vector<kernel::ThumbnailItem> items;
    if (const auto* part = qobject_cast<const doc::Document*>(&document)) {
        for (const doc::Body& body : part->model().bodies) {
            if (body.visible && !body.shape.IsNull()) {
                const kernel::ExportBody whole = doc::exportBodyOf(body, part->model(), false);
                items.push_back({whole.shape, whole.color, whole.faces, gp_Trsf()});
            }
        }
    } else if (const auto* a = qobject_cast<const assembly::AssemblyDocument*>(&document)) {
        assembly::AssemblyModel shown = a->model(); // where the window shows them: moved by the exploded view
        for (assembly::Component& c : shown.components) {
            c.placement = assembly::Placement::of(c.shown());
            if (c.apart) {
                const auto moved = std::make_shared<assembly::AssemblyModel>(*c.apart->assembly);
                for (assembly::Component& inner : moved->components) {
                    inner.placement = assembly::Placement::of(inner.shown());
                }
                c.assembly = moved;
                c.part = c.apart->part;
            }
        }
        const assembly::AssemblyExport whole = assembly::exportOf(shown, false);
        for (const kernel::StepInstance& instance : whole.instances) {
            for (const kernel::ExportBody& body : whole.parts[instance.part].bodies) {
                items.push_back({body.shape, body.color, body.faces, instance.at});
            }
        }
    }
    return items;
}

// Which way X, Y and Z point in the picture, in its lower left corner.
void drawAxes(QPainter& painter, const kernel::ViewDirection& view, int size) {
    const gp_XYZ eye = view.eye.Normalized();
    gp_XYZ right = view.up.Crossed(eye);
    right.Normalize();
    const gp_XYZ up = eye.Crossed(right);
    const QPointF origin(size * 0.07, size * 0.93);
    const double length = size * 0.05;
    const struct {
        gp_XYZ axis;
        QColor color;
        const char* name;
    } axes[] = {{{1, 0, 0}, QColor(200, 40, 40), "X"}, {{0, 1, 0}, QColor(30, 150, 60), "Y"}, {{0, 0, 1}, QColor(40, 80, 210), "Z"}};
    QFont font = painter.font();
    font.setPixelSize(std::max(10, size / 50));
    font.setBold(true);
    painter.setFont(font);
    for (const auto& a : axes) {
        const QPointF to(a.axis.Dot(right), -a.axis.Dot(up));
        painter.setPen(QPen(a.color, std::max(1.5, size / 400.0)));
        if (std::hypot(to.x(), to.y()) < 0.2) { // towards the eye or away from it
            painter.drawText(origin + QPointF(4, -4), QString::fromLatin1(a.name) + QLatin1String(a.axis.Dot(eye) > 0 ? " (towards you)" : " (away)"));
            continue;
        }
        painter.drawLine(origin, origin + to * length);
        painter.drawText(origin + to * (length + font.pixelSize() * 0.8) - QPointF(font.pixelSize() * 0.3, -font.pixelSize() * 0.35),
                         QString::fromLatin1(a.name));
    }
}

} // namespace

QByteArray pictureOf(const doc::DocumentBase& document, const QString& view, int size, QString* error,
                     kernel::ThumbnailFrame* frame, bool keep) {
    const auto fail = [error](const QString& why) {
        if (error) {
            *error = why;
        }
        return QByteArray();
    };
    if (const auto* d = qobject_cast<const drawing::DrawingDocument*>(&document)) {
        const drawing::DrawingModel& model = d->model();
        if (model.sheets.empty()) {
            return fail(QStringLiteral("The drawing has no sheet."));
        }
        const int index = std::clamp(d->sheetIndex(), 0, static_cast<int>(model.sheets.size()) - 1);
        const drawing::Sheet& sheet = model.sheets[static_cast<size_t>(index)];
        const QImage image = drawing::imageOf(drawing::displayOf(model, sheet), size * 25.4 / std::max(sheet.width(), 1.0));
        return image.isNull() ? fail(QStringLiteral("The sheet could not be drawn.")) : png(image);
    }
    const std::vector<kernel::ThumbnailItem> items = itemsOf(document);
    if (items.empty()) {
        return fail(QStringLiteral("There is nothing to see: the document has no visible bodies."));
    }
    const kernel::ViewDirection direction = directionOf(view);
    std::vector<std::uint8_t> pixels;
    kernel::ThumbnailFrame used = frame ? *frame : kernel::ThumbnailFrame{};
    try {
        pixels = kernel::drawThumbnail(items, size, direction, &used, keep);
    } catch (const std::exception& e) {
        return fail(QStringLiteral("The picture could not be drawn: %1").arg(QString::fromUtf8(e.what())));
    }
    if (pixels.empty()) {
        return fail(QStringLiteral("There is nothing to see: the bodies have no size."));
    }
    QImage picture(size, size, QImage::Format_RGB32);
    picture.fill(QColor(246, 247, 249));
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.drawImage(0, 0, QImage(pixels.data(), size, size, size * 4, QImage::Format_RGBA8888));
    if (const auto* a = qobject_cast<const assembly::AssemblyDocument*>(&document)) {
        // The explode lines, over the model as in the window.
        QPen pen(QColor(217, 115, 26), std::max(1.5, size / 450.0), Qt::DashDotLine);
        painter.setPen(pen);
        for (const assembly::ExplodeLine& l : a->model().explodeLines) {
            const auto from = kernel::thumbnailPoint(l.from.XYZ(), size, direction, used);
            const auto to = kernel::thumbnailPoint(l.to.XYZ(), size, direction, used);
            painter.drawLine(QPointF(from[0], from[1]), QPointF(to[0], to[1]));
        }
    }
    drawAxes(painter, direction, size);
    if (frame) {
        *frame = used;
    }
    painter.end();
    return png(picture);
}

} // namespace bl::mcp
