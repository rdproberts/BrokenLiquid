#include "mcp/Picture.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyExchange.h"
#include "doc/Document.h"
#include "doc/PartExchange.h"
#include "drawing/Display.h"
#include "board/BoardDocument.h"
#include "drawing/DrawingDocument.h"
#include "drawing/Output.h"
#include "kernel/Thumbnail.h"

#include <QBuffer>
#include <QFileInfo>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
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
        const assembly::AssemblyExport whole = assembly::exportOf(a->model(), false, true); // where the window shows them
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

QByteArray pictureOf(const doc::DocumentBase& document, const Shot& shot, QString* error, kernel::ThumbnailFrame* frame,
                     kernel::PictureMeshes* meshes) {
    const int size = shot.size;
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
    if (const auto* b = qobject_cast<const board::BoardDocument*>(&document)) {
        const QImage image = board::pictureOf(b->design(), size);
        return image.isNull() ? fail(QStringLiteral("There is nothing to see: the circuit has nothing on its pages.")) : png(image);
    }
    const std::vector<kernel::ThumbnailItem> items = itemsOf(document);
    if (items.empty()) {
        return fail(QStringLiteral("There is nothing to see: the document has no visible bodies."));
    }
    const kernel::ViewDirection direction = directionOf(shot.view);
    std::vector<std::uint8_t> pixels;
    kernel::ThumbnailFrame used = frame ? *frame : kernel::ThumbnailFrame{};
    try {
        pixels = kernel::drawThumbnail(items, size, direction, &used, shot.keep, meshes, shot.coarse);
    } catch (const std::exception& e) {
        return fail(QStringLiteral("The picture (%1 pixels, %2 bodies) could not be drawn: %3. The documents are as they were. Try "
                                   "quality \"coarse\", a smaller size, or a picture of one sub-assembly or part.")
                        .arg(size)
                        .arg(items.size())
                        .arg(QString::fromUtf8(e.what())));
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

const doc::DocumentBase* documentCalled(const std::vector<doc::DocumentBase*>& open, const doc::DocumentBase* active, const QString& name,
                                        QString* error) {
    const QString wanted = name.trimmed();
    if (wanted.isEmpty()) {
        if (!active) {
            *error = QStringLiteral("No document is open.");
        }
        return active;
    }
    // Its path before its title, a title before a file name: the first that says which one it is.
    const std::function<bool(const doc::DocumentBase&)> ways[] = {
        [&](const doc::DocumentBase& d) { return !d.filePath().isEmpty() && QFileInfo(d.filePath()) == QFileInfo(wanted); },
        [&](const doc::DocumentBase& d) { return d.title() == wanted; },
        [&](const doc::DocumentBase& d) { return d.title().compare(wanted, Qt::CaseInsensitive) == 0; },
        [&](const doc::DocumentBase& d) {
            const QFileInfo file(d.filePath());
            return !d.filePath().isEmpty() && (file.fileName().compare(wanted, Qt::CaseInsensitive) == 0 ||
                                               file.completeBaseName().compare(wanted, Qt::CaseInsensitive) == 0);
        },
    };
    for (const auto& fits : ways) {
        const doc::DocumentBase* found = nullptr;
        int count = 0;
        for (const doc::DocumentBase* d : open) {
            if (fits(*d)) {
                found = d;
                ++count;
            }
        }
        if (count == 1) {
            return found;
        }
        if (count > 1) {
            *error = QStringLiteral("%1 documents are called %2: give the path of the file.").arg(count).arg(wanted);
            return nullptr;
        }
    }
    QStringList titles;
    for (const doc::DocumentBase* d : open) {
        titles << d->title();
    }
    *error = titles.isEmpty() ? QStringLiteral("No document is open.")
                              : QStringLiteral("No open document is called %1. Open: %2.").arg(wanted, titles.join(QStringLiteral(", ")));
    return nullptr;
}

Reply Pictures::take(const std::vector<doc::DocumentBase*>& open, const doc::DocumentBase* active, const Shot& shot) {
    Reply reply;
    const doc::DocumentBase* document = documentCalled(open, active, shot.document, &reply.text);
    if (!document) {
        reply.error = true;
        return reply;
    }
    reply.png = pictureOf(*document, shot, &reply.text, &m_frames[document->id()], &m_meshes);
    reply.error = reply.png.isEmpty();
    if (!reply.error) {
        reply.text = qobject_cast<const drawing::DrawingDocument*>(document) || qobject_cast<const board::BoardDocument*>(document)
                         ? QStringLiteral("%1.").arg(document->title())
                         : QStringLiteral("%1, seen from %2.").arg(document->title(), shot.view);
        if (document != active && active) {
            reply.text += QStringLiteral(" The active document is %1.").arg(active->title());
        }
    }
    return reply;
}

} // namespace bl::mcp
