#include "doc/Thumbnail.h"

#include "doc/Archive.h"
#include "doc/PartExchange.h"

#include <spdlog/spdlog.h>

#include <QBuffer>

#include <algorithm>
#include <exception>
#include <mutex>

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

namespace {

bool same(const std::vector<kernel::ThumbnailItem>& a, const std::vector<kernel::ThumbnailItem>& b) {
    return std::ranges::equal(a, b, [](const kernel::ThumbnailItem& x, const kernel::ThumbnailItem& y) {
        if (!x.shape.IsEqual(y.shape) || x.color != y.color ||
            !std::ranges::equal(x.faces, y.faces, [](const auto& p, const auto& q) { return p.first.IsSame(q.first) && p.second == q.second; })) {
            return false;
        }
        for (int row = 1; row <= 3; ++row) {
            for (int column = 1; column <= 4; ++column) {
                if (x.placement.Value(row, column) != y.placement.Value(row, column)) {
                    return false;
                }
            }
        }
        return true;
    });
}

QByteArray drawn(const std::vector<kernel::ThumbnailItem>& items) {
    std::vector<std::uint8_t> pixels;
    try {
        pixels = kernel::drawThumbnail(items, kThumbnailSize);
    } catch (const std::exception& e) { // the file is saved without one
        spdlog::warn("no thumbnail: {}", e.what());
    }
    return pixels.empty() ? QByteArray()
                          : thumbnailOf(QImage(pixels.data(), kThumbnailSize, kThumbnailSize, kThumbnailSize * 4, QImage::Format_RGBA8888));
}

} // namespace

QByteArray thumbnailOf(const std::vector<kernel::ThumbnailItem>& items) {
    // Saved again without a change to be seen (a name, a mate that holds the same): the picture made last.
    static std::mutex lock;
    static std::vector<kernel::ThumbnailItem> last;
    static QByteArray picture;
    {
        const std::scoped_lock hold(lock);
        if (!picture.isEmpty() && same(items, last)) {
            return picture;
        }
    }
    const QByteArray made = drawn(items);
    const std::scoped_lock hold(lock);
    last = items;
    picture = made;
    return made;
}

QByteArray thumbnailOf(const PartModel& model) {
    std::vector<kernel::ThumbnailItem> items;
    for (const Body& body : model.bodies) {
        if (body.visible && !body.shape.IsNull()) {
            const kernel::ExportBody whole = exportBodyOf(body, model, false);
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
