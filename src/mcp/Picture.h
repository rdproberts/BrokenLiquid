#pragma once

// Pictures of documents for assistants (PLAN.md 6.13), drawn without a graphics card, so that they
// are the same with the window and without it.

#include <QByteArray>
#include <QString>

namespace bl::doc {
class DocumentBase;
}

namespace bl::mcp {

// A PNG of `document`, `size` pixels wide: a part or assembly seen from `view` ("iso", "front",
// "back", "top", "bottom", "left" or "right"), a drawing as its sheet shown. Empty, with `error`, when
// there is nothing to see.
QByteArray pictureOf(const doc::DocumentBase& document, const QString& view, int size, QString* error);

} // namespace bl::mcp
