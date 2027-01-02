#pragma once

// What a part needs on the board: its pads, what is printed round them, and the room it takes. Drawn for the top side,
// in whole nanometres round the point the part is placed by.

#include "board/BodySeat.h"
#include "board/Layer.h"
#include "planar/Area.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <variant>

namespace bl::board {

using planar::Length;
using planar::Point;

enum class PadShape { Circle, Rectangle, Rounded, Obround, Polygon };

struct Hole {
    Length width = 0, height = 0; // with round ends; a slot when they differ
    bool plated = true;           // copper in it joins the layers

    bool operator==(const Hole&) const = default;
};

struct Pad {
    QString number; // of the pin; empty: joined to nothing
    PadShape shape = PadShape::Rectangle;
    Point at;
    Point size;               // width and height before it is turned; circles use the width, polygons neither
    double angle = 0.0;       // degrees, counter-clockwise; the hole turns with it
    Length corner = 0;        // radius of a rounded one
    QList<Point> outline;     // of a polygon, round `at`
    std::optional<Hole> hole; // with one, the copper is on every layer
    bool bottom = false;      // for a pad without a hole: it is on the other side
    // Openings in the solder mask and in the stencil for the paste. How far they go beyond the copper, or stay inside it
    // below zero; empty: what the board's rules say. More of any shape are areas among the prints.
    bool hasMask = true, hasPaste = true; // a pad with a hole gets no paste
    std::optional<Length> mask, paste;

    bool operator==(const Pad&) const = default;
};
inline constexpr Length kMaskGrowth = 50'000; // of an opening beyond its pad, when the pad does not say. Our own choice
planar::Area copperOf(const Pad& pad); // empty when the hole takes all of it
planar::Area holeOf(const Pad& pad);   // empty without one

// What is drawn on a layer.
struct PrintLine {
    Point from, to; // the same: a dot
    Length width = 0;

    bool operator==(const PrintLine&) const = default;
};
struct PrintArc {
    Point centre;
    Length radius = 0, width = 0;
    double from = 0.0, sweep = 360.0; // degrees, counter-clockwise

    bool operator==(const PrintArc&) const = default;
};
struct PrintArea {
    QList<Point> outline;

    bool operator==(const PrintArea&) const = default;
};
inline const QString kPen = QStringLiteral("stroke"); // the name of our own alphabet, which a pen draws
struct PrintText {
    Point at;     // its middle
    QString text; // {reference} and {value} stand for what the part has
    Length height = 0, width = 0; // of a capital letter, and of the lines it is drawn with
    double angle = 0.0;           // degrees
    QString font;                 // kPen or one of the computer's; empty: nobody has chosen one, as in most footprints

    // What follows from the board, and is never saved.
    QString displayed; // with its fields filled in; null: it has none
    Length span = 0;   // what a dimension of the outline measures

    bool operator==(const PrintText&) const = default;
};
struct Print {
    Layer layer;
    std::variant<PrintLine, PrintArc, PrintArea, PrintText> shape;

    bool operator==(const Print&) const = default;
};
planar::Area areaOf(const Print& print); // for a text without a font, about the box round it
planar::Area inkOf(Print print);         // what is really printed: such a text is written with the pen, a line without a width is thin
inline constexpr Length kHairline = 50'000; // that

// The 3D body on the board.
struct FootprintBody {
    QString name;
    double offset[3]{}, turn[3]{}; // mm, and degrees round x, y and z in this order
    double height = 0.0;           // of the part above the board in mm; 0: unknown

    bool operator==(const FootprintBody&) const = default;
};

struct Footprint {
    QString name; // unique in a library: "SOIC-8"
    QString description;
    QList<Pad> pads;
    QStringList shared; // numbers that several pads have on purpose: the feet of a shield
    QList<Print> prints;
    QList<Point> courtyard;      // the room it takes, with what is needed to place it
    std::optional<Point> pinOne; // where its mark is
    FootprintBody body;
    std::optional<BodySeat> seat; // pins picked on a solid model

    bool operator==(const Footprint&) const = default;
};

// What is wrong with it, in plain words: pads that overlap or are closer than `gap`, two pads with one number, print on
// pads, no mark for pin 1, a courtyard that leaves something out.
QStringList faultsOf(const Footprint& footprint, Length gap = 100'000);

inline constexpr int kFootprintSchema = 1;
nlohmann::json toJson(const Print& print);
Print printFrom(const nlohmann::json& j, Length limit); // of its places; throws like footprintFrom
nlohmann::json toJson(const Footprint& footprint);
Footprint footprintFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::board
