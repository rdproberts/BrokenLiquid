#pragma once

// Pictures of documents for assistants (PLAN.md 6.13), drawn without a graphics card, so that they
// are the same with the window and without it.

#include "kernel/Thumbnail.h"

#include <QByteArray>
#include <QString>

namespace bl::doc {
class DocumentBase;
}

namespace bl::mcp {

// A PNG of `document`, `size` pixels wide: a part or assembly seen from `view` ("iso", "front",
// "back", "top", "bottom", "left" or "right"), a drawing as its sheet shown. An assembly is shown as
// it is shown in the window: in the exploded view shown, with its explode lines. Empty, with
// `error`, when there is nothing to see. `frame` and `keep` as for kernel::drawThumbnail: what the
// picture shows, and showing that again instead of fitting the model.
QByteArray pictureOf(const doc::DocumentBase& document, const QString& view, int size, QString* error,
                     kernel::ThumbnailFrame* frame = nullptr, bool keep = false);

} // namespace bl::mcp
