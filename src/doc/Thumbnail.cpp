#include "doc/Thumbnail.h"

#include "doc/Archive.h"
#include "doc/PartExchange.h"

#include <spdlog/spdlog.h>

#include <QBuffer>

#include <exception>

namespace bl::doc {

QByteArray thumbnailOf(const QImage& picture) {
    if (picture.isNull()) {
        return {};
    }
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    const bool large = picture.width() > kThumbnailSize || picture.height() > kThumbnailSize;
    (large ? picture.scaled(kThumbnailSize, kThumbnailSize, Qt::KeepAspectRatio, Qt::SmoothTransformation) : picture).save(&buffer, "PNG");
    return png;
}

QByteArray thumbnailOf(const std::vector<kernel::ThumbnailItem>& items) {
    std::vector<std::uint8_t> pixels;
    try {
        pixels = kernel::drawThumbnail(items, kThumbnailSize);
    } catch (const std::exception& e) { // the file is saved without one
        spdlog::warn("no thumbnail: {}", e.what());
    }
    return pixels.empty() ? QByteArray()
                          : thumbnailOf(QImage(pixels.data(), kThumbnailSize, kThumbnailSize, kThumbnailSize * 4, QImage::Format_RGBA8888));
}

QByteArray thumbnailOf(const PartModel& model) {
    std::vector<kernel::ThumbnailItem> items;
    for (const Body& body : model.bodies) {
        if (body.visible && !body.shape.IsNull()) {
            const kernel::ExportBody whole = exportBodyOf(body, model.color, false);
            items.push_back({whole.shape, whole.color, whole.faces, gp_Trsf()});
        }
    }
    return thumbnailOf(items);
}

QImage thumbnailIn(const QString& path) {
    const QByteArray png = readArchiveEntry(path, QString::fromLatin1(kThumbnailEntry));
    return png.size() > 4 * 1024 * 1024 ? QImage() : QImage::fromData(png, "PNG");
}

} // namespace bl::doc
