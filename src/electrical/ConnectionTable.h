#pragma once

#include "electrical/Project.h"

#include <array>

namespace bl::electrical::table {

enum Field { Number, From, FromPin, To, ToPin, Type, Colour, Size, Signal, CableTag, CoreMark, Loom, Note, Count };
using Cells = std::array<QString, Count>;
QStringList headings();

// Null cells leave a value alone. A supplied empty string clears it.
struct Row {
    Cells cells;
    QUuid id; // table edits keep the wire even when changing its number
    bool create = false;
};
struct Sheet {
    QStringList titles;
    QList<QStringList> rows;
    QList<int> mapping; // field for each source column, -1 to skip
    QChar separator;
    bool header = true;
    int above = 0; // lines over the headings, such as a title, that are left out of `rows`
    QList<Row> mapped() const;
};
Sheet read(const QByteArray& csv);
void splitEnd(Cells& cells, Field device, const QString& address);

struct Issue {
    int row, field;
    QString reason;
};
struct Preview {
    Project project;
    QStringList added, changed, same, devices;
    QStringList pins; // new ones on devices that were there: perhaps a slip
    QList<Issue> issues;
    QList<QUuid> ids;
    bool different() const { return !added.empty() || !changed.empty(); }
    void requireValid() const;
};

QList<Cells> rowsOf(const Project& project);
QByteArray csvOf(const Project& project);
Preview preview(const Project& before, const QList<Row>& rows);

} // namespace bl::electrical::table
