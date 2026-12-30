#pragma once

// Tables as CSV files, the way spreadsheets write and read them.

#include <QByteArray>
#include <QStringList>

#include <optional>

namespace bl::doc::csv {

struct Table {
    QList<QStringList> rows;            // empty lines left out
    QChar separator = QLatin1Char(','); // a semicolon or a tab where the comma is the decimal sign
};

// Reads UTF-8, UTF-16 and what spreadsheets write without saying so, the computer's own code page. The separator is
// the one a first line "sep=;" names, or the one after the first cell. Nothing when the quotes do not match up.
std::optional<Table> read(const QByteArray& bytes);

// One line, with quotes where a cell needs them.
QString line(const QStringList& cells);
// The text with an apostrophe before it where a spreadsheet would run it as a formula: "=1+1", "@SUM(A1)". Numbers stay numbers.
// For tables that are read by people and spreadsheets, and not by this program again.
QString inert(const QString& cell);

} // namespace bl::doc::csv
