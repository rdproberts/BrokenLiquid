#pragma once

// The small picture in a native file (thumb.png, ADR 0008), for the Home screen and file lists.

#include "doc/PartModel.h"
#include "kernel/Thumbnail.h"

#include <QByteArray>
#include <QImage>
#include <QString>

#include <vector>

namespace bl::doc {

inline constexpr int kThumbnailSize = 256;

// As PNG; empty when there is nothing to see.
QByteArray thumbnailOf(const PartModel& model); // the visible bodies
QByteArray thumbnailOf(const std::vector<kernel::ThumbnailItem>& items);
QByteArray thumbnailOf(const QImage& picture); // made small enough

// What the file at `path` has; null if it has none.
QImage thumbnailIn(const QString& path);

} // namespace bl::doc
