#pragma once

// A component as a library has it: a symbol, one footprint or more with the 3D body of each, and the table of which pin is
// which pad, picked and placed as one thing. (One that is placed is a board::Component, in Circuit.h.)

#include "board/Design.h"
#include "board/Packages.h"
#include "doc/ElectricalData.h"
#include "electrical/Quantity.h"

#include <functional>

namespace bl::board {

using electrical::Quantity;

// A pin whose pads have other numbers than its own. Without pads it has none, on purpose.
struct PinPads {
    QString pin;
    QStringList pads;

    bool operator==(const PinPads&) const = default;
};

struct FootprintChoice {
    QString footprint; // its name
    // The 3D body: worked out from these dimensions, or else a model, which is a file in the library's folder `bodies`.
    std::optional<Package> package;
    QString model;
    QList<PinPads> pins; // the others are on the pad with their own number
    QStringList alone;   // pads that belong to no pin, on purpose: those that only hold the part

    QString pinOf(const QString& pad) const; // empty: none
    QStringList padsOf(const QString& pin) const;
    bool operator==(const FootprintChoice&) const = default;
};

struct LibraryPart {
    QString name; // unique in its library
    QString description;
    // What a placed one gets as its value. A family has none: it stands for all values of its kind, one of which is given to
    // each when it is placed. "Resistor 0603 1%" is one, and "10k" goes with it.
    QString value;
    Quantity family = Quantity::None;
    QString symbol;
    QList<FootprintChoice> footprints; // the first is the usual one; none: it can only be drawn
    QList<MakerNumber> numbers;        // the first is the preferred one
    QList<Field> fields;               // what else is known of it: tolerance, power, voltage
    QStringList words;                 // to find it by, besides all of the above
    QString dataSheet;                 // a web address
    QString built;                     // who has built a board with it, and when; empty: nobody that we know of
    // Where a design's copy comes from. A library's own have neither.
    QUuid library;
    QString original; // its name there
    doc::ElectricalSpec electrical; // also a harness item when it has a kind
    QString partFile; // mechanical part, relative to the library or absolute

    const FootprintChoice* choice(const QString& footprint) const;
    bool operator==(const LibraryPart&) const = default;
};

inline constexpr int kPartSchema = 1;
nlohmann::json toJson(const LibraryPart& part);
LibraryPart partFrom(const nlohmann::json& j); // throws std::runtime_error with the reason
QByteArray fileOf(const LibraryPart& part);

// A component with everything it is made of.
struct WholePart {
    LibraryPart part;
    std::shared_ptr<const electrical::Symbol> symbol; // null: not found
    QMap<QString, std::shared_ptr<const Footprint>> footprints;
    QMap<QString, QByteArray> models; // the files, by name
};

// What is missing, or does not fit together, in plain words; empty: it can be used as it is. Whether its symbol and footprints
// are good by themselves is asked with their own faultsOf.
QStringList faultsOf(const WholePart& whole);

// Takes copies of a component and all it uses into the design, and returns the component's name there. One that is already
// there is used again; where something else has its name, the copy gets another: "SOIC-8 (2)".
QString keep(Design& design, const WholePart& whole);
// The same, and a new part of the circuit made from it, with the next free reference. It is not on a page yet.
// `value` empty: the component's own. `footprint`: by its name in the library; empty: the usual one.
Component take(Design& design, const WholePart& whole, const QString& value = {}, const QString& footprint = {});
// The same for a symbol or a footprint alone: its name in the design.
QString keepOwn(Design& design, electrical::Symbol symbol);
QString keepOwn(Design& design, Footprint footprint);
// The component again as a library has it, from the design's copies; its name is the design's.
WholePart wholePart(const Design& design, const LibraryPart& part);

} // namespace bl::board
