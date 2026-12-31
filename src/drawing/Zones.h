#pragma once

// The fields of a sheet: "B4" is where row B and column 4 cross. They are read from the letters and numbers outside the border,
// so a place is called what a reader finds there on paper, whichever corner a template counts from.

#include "drawing/SheetFormat.h"

#include <QStringList>

#include <vector>

namespace bl::drawing {

class Zones {
public:
    explicit Zones(const SheetFormat& format);

    bool empty() const { return m_rows.names.isEmpty() && m_columns.names.isEmpty(); } // small sheets have none
    QString at(P2 p) const; // outside the border the field next to it; empty where there are none

private:
    struct Strip {
        QStringList names;        // in the direction of the axis
        std::vector<double> ends; // of each but the last
        QString at(double place) const;
    };
    Strip m_rows, m_columns; // from the bottom, from the left
};

} // namespace bl::drawing
