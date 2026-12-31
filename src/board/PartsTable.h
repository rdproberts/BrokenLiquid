#pragma once

// The parts list as a table on the pages of a circuit. A table takes the rows that fit under it, goes on beside itself while there
// is room, and the next table of the design, in the order of the pages, goes on where it ended.

#include "board/PartsList.h"

namespace bl::board {

struct LaidTable {
    QUuid id;
    int page = 0;
    drawing::Box2 box;
    std::vector<drawing::Item> items; // each belongs to the table
    int first = 0, rows = 0; // of the list
    int left = 0;            // that no table shows: the table says so
    std::vector<std::size_t> references; // of the items: the lines of references, "C1, C2, C5,"
};
struct TextTable; // the list as texts
std::shared_ptr<const TextTable> textsOf(const Design& design);
// Every table of the design. `only`: as it is here instead of in the design, or not in it at all. `texts`: what was worked out
// before, for a table that follows the pointer.
std::vector<LaidTable> partsTables(const Design& design, const Page* only = nullptr, std::shared_ptr<const TextTable> texts = {});
// Where a table goes that has a page to itself.
Point tableCorner(const Design& design, const Page& page);
// Puts tables on new pages until all rows are shown. The pages that were made.
QList<QUuid> addTablePages(Design& design);

} // namespace bl::board
