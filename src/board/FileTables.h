#pragma once

// The tables that go with a board to those who fit its parts, compared with the board: the placement file with the layout, and the
// parts list with the circuit. What a table is, and what its columns are, is told from their headings.

#include "board/Design.h"

namespace bl::board {

struct TableFinding {
    bool placement = false; // otherwise it is about the parts list
    QString text;
    std::optional<Point> at; // on the board
    QUuid item;              // the part on the board; null: none
};
// `origin`: what the places count from; none: it is told from the table. Nothing: it is neither of the two.
std::optional<std::vector<TableFinding>> tableFindings(const Design& design, const QByteArray& table, std::optional<Point> origin);

} // namespace bl::board
