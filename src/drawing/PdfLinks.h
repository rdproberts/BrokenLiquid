#pragma once

// Links and bookmarks of a PDF. Qt writes the pages and has no way to say either, so they are added behind what it has written: a
// PDF may be changed by appending objects that take the place of others. A file without them stays as Qt wrote it, byte by byte.

#include "drawing/Curves.h"

#include <QByteArray>
#include <QString>

#include <optional>
#include <vector>

namespace bl::drawing {

// Sheets count from 0 in the file, places on them are in mm, Y up.
struct PdfLink {
    int sheet = 0;
    Box2 area; // that is clicked
    int to = 0;
    std::optional<P2> at; // where on that sheet; none: all of it
};
struct PdfBookmark {
    QString title;
    int sheet = 0;
    int level = 0; // 1: under the last one before it with 0
};
struct PdfExtras {
    std::vector<PdfLink> links;
    std::vector<PdfBookmark> bookmarks;
    std::vector<int> numbers; // what each sheet is called in the reader, where that is not its place in the file

    bool empty() const { return links.empty() && bookmarks.empty() && numbers.empty(); }
};

// What goes behind a PDF that Qt has written so that it has them. `heights`: of its sheets, in mm. Throws std::runtime_error when
// the file is not built as Qt builds them.
QByteArray appendixOf(const QByteArray& pdf, const PdfExtras& extras, const std::vector<double>& heights);

} // namespace bl::drawing
