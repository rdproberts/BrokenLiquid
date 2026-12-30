#pragma once

// The parts list of a circuit: parts that are the same thing to buy stand in one row, with how many there are and where they
// go. It is worked out from the parts each time, and editing it changes the parts.

#include "board/Design.h"
#include "electrical/PartValue.h"

#include <vector>

namespace bl::board {

struct PartsColumn {
    QString key, title;
    bool editable = false; // the others follow from something else
};
QList<PartsColumn> partsColumns(const Design& design); // all it can have: the fixed ones, then the fields of its parts
QString titleOf(const QString& column);

struct PartsRow {
    std::vector<PartUse> uses; // in the order of their references
    QStringList references;
    bool fitted = true;
    electrical::PartValue value;

    const Component& first() const { return *uses.front().component; }
    QList<QUuid> components() const; // each once: one in a block that is used twice counts as two, and is one
};
enum class PartsBy {
    Kind, // a row for all that are the same: by the letters of their reference, then by size
    Part, // a row for each part of the circuit, by its reference
};
// The rows point into the design. Parts are the same when nothing that is known of them differs: values by what they mean, so
// "100n" goes with "0.1 µF". With the same part number the library's name for them does not matter.
std::vector<PartsRow> partsOf(const Design& design, bool notFitted = true, PartsBy by = PartsBy::Kind);
// What the row says in a column. Of a value that was typed in several ways, the one most parts have.
QString cellOf(const Design& design, const PartsRow& row, const QString& column);
int compareCells(const Design& design, const PartsRow& one, const PartsRow& other, const QString& column); // for sorting

// What somebody should look at before parts are bought, in words: one part number for different things, and rows that differ
// only in what no column shows.
QStringList remarksOn(const Design& design, const std::vector<PartsRow>& rows, const QStringList& columns);

QList<MakerNumber> alternativesOf(const Design& design, const Component& component);
QString textOf(const QList<MakerNumber>& numbers); // "CT-1 (Contoso); FK-2 (Fabrikam)"
QList<MakerNumber> makerNumbersFrom(const QString& text);

// Changes what a column says of these parts, all or none. Returns why it cannot be, in words; empty: done.
QString setCell(Design& design, const QList<QUuid>& components, const QString& column, const QString& text);

// The list as a file for spreadsheets and for those who fit the parts: UTF-8, with a comma between the cells. A text that a
// spreadsheet would run as a formula has an apostrophe before it.
QByteArray partsCsv(const Design& design, const PartsSetup& setup);

} // namespace bl::board
