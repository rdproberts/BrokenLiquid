#pragma once

// The pages of a circuit as files and on paper. They are written by what writes drawings (drawing/Output.h); what is said here is
// where the links of a PDF lead, what its bookmarks are called, and which colours things have.
//
// In a PDF one gets from a page mark to the place it names, from the box of a block to the block's page and from its pins to the
// ports there, from a reference in the parts list to the symbol, and from the reference at a symbol to the next piece of the same
// component, or else to its row in the parts list. Links to pages that are not in the file are left out.

#include "board/Design.h"
#include "drawing/Output.h"

namespace bl::board {

struct PagesWanted {
    QList<int> pages; // their places in the circuit, from 0, in this order; empty: all
    bool color = false;
};

// They hold what they need of the design, so they can be written in the background while it is edited.
drawing::SheetSet sheetsFor(const Design& design, const QString& title, const PagesWanted& wanted = {});
// As drawing::exportSheets: one PDF, or an SVG, DXF or PNG for each page.
QStringList exportPages(const Design& design, const QString& title, const QString& path, const PagesWanted& wanted, QString* error);

// Those of the pages from which something hangs over the edge of the paper, which cuts it off.
QList<int> pagesOffPaper(const Design& design, const QList<int>& pages);

// Pages as people write them, counted from 1: "1-3, 5". Empty text: all. Nothing with `error` set where it cannot be read or a page
// is not there.
QList<int> pagesFrom(const QString& text, int count, QString* error);

} // namespace bl::board
