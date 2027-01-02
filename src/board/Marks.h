#pragma once

// What is printed on a board, or helps to make it: texts in a pen alphabet of our own or any font, logos, alignment marks, tooling
// holes, dimensions and tables. And the names of the parts put in order.

#include "board/Design.h"

#include <QDateTime>

namespace bl::board {

class BoardDocument;
class Check;

// --- texts -------------------------------------------------------------------------------------------------------

// The strokes of a text in the pen alphabet. Throws std::invalid_argument when that has no such letter.
std::vector<PrintLine> lettering(const PrintText& text, bool bottom);
// All that is printed of a text, in the pen alphabet when it names no font. Mirrored on the bottom. Throws likewise.
planar::Area textInk(const PrintText& text, bool bottom);
// With the fields in its text filled in: {name}, {revision}, {date}, {layer}, and alone {layers}, {drills}, {width} and {depth}.
Print filledIn(const Design& design, Print print);
void resolveMarks(Design& design); // the same for all drawings on the board
void setDay(Design& design, const QDateTime& made); // what {date} says, where the design gives no day itself; not valid: today
Length lineMinimum(const Design& design, Layer layer); // what the rules ask of a line there; 0: nothing

// --- logos -------------------------------------------------------------------------------------------------------

struct Logo {
    Print print;
    Length thinnest = 0; // about as wide as its thinnest line
    QString warning;     // that is less than `minimum`
};
// From closed lines in SVG or DXF, or what is dark in a picture. `width`: of the whole, before it is turned.
Logo readLogo(const QString& file, Layer layer, Point at, Length width, double angle, Length minimum);

// --- onto the board ---------------------------------------------------------------------------------------------

// These throw std::invalid_argument, with the reason in words, when it cannot be.
QUuid putMark(Design& design, Print print, bool negative = false, Length freeRing = 0);
void outlineDimensions(Design& design, Point at, Length height, Length thickness); // the width at that height, the depth at that side
void toolingHole(BoardDocument& board, Point at, Length diameter);                 // in the sketch of the outline
// A round piece of copper with a ring round it that is free of copper and mask.
Drawing alignmentDot(Point at, Length diameter, Length ring, bool bottom);
void checkDot(const Check& check, const Design& design, const Drawing& dot); // whether there is room for it
void alignmentDots(Design& design, const QList<Point>& centres, Length diameter, Length ring, bool bottom); // three

// --- names of parts ----------------------------------------------------------------------------------------------

struct LabelStyle {
    Length height = 1'000'000, width = 150'000;
    double angle = 0.0;  // as they are read, whichever way the part is turned
    bool values = true;  // as well as the references
};
struct ArrangedLabels {
    int placed = 0;
    QStringList without; // parts for whose labels there is no room: these stay as they were
};
// Puts the labels beside their parts, or else on them, where they lie on no pad, hole, part or other print. `only`: of these
// parts; empty: of all. Locked parts keep theirs.
ArrangedLabels arrangeLabels(Design& design, const LabelStyle& style, const QSet<QUuid>& only = {});

} // namespace bl::board
