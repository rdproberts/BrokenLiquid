#pragma once

// The circuit of a board: its parts, the pages they are drawn on, and the nets worked out from them. See ADR 0017.

#include "board/NumberingRule.h"
#include "board/Rules.h"
#include "electrical/Page.h"

#include <QHash>

#include <optional>
#include <vector>

namespace bl::board {

using electrical::Page;
using electrical::Pin;
using electrical::PinSource;

// The boxes one goes through to reach a block, from the outside in; empty: the circuit itself. A block that is used
// twice is there twice, with parts and nets of its own each time.
using Path = QList<QUuid>;

struct Field {
    QString name, value;

    bool operator==(const Field&) const = default;
};

// The reference a part has in one use of its block.
struct Reference {
    Path path;
    QString text;

    bool operator==(const Reference&) const = default;
};

struct MakerNumber {
    QString maker, number;

    bool operator==(const MakerNumber&) const = default;
};

struct Component {
    QUuid id;
    QString reference, value, partNumber; // "R1", "10k", the maker's or one's own number
    QList<Field> fields;
    bool doNotFit = false;
    QString symbol, footprint; // names of the copies the design keeps
    QString part; // the library's component it was placed as, by the name of the design's copy; empty: by hand
    QList<Reference> references; // inside a block: one for each use of it, as far as they are given
    bool fresh = false;  // its reference was given when it was placed, and nobody has numbered or typed it since
    bool locked = false; // it keeps its reference when the parts are numbered again
    std::optional<QList<MakerNumber>> alternatives; // what can be fitted instead; none: what the library says

    // Which units of it are drawn is on the pages.
    bool operator==(const Component&) const = default;
};

// A part of the circuit with pages of its own (Page::block), drawn elsewhere as a box.
struct Block {
    QUuid id;
    QString name;

    bool operator==(const Block&) const = default;
};

// One pin of one real part.
struct PinRef {
    Path path;
    QUuid component;
    QString number;

    bool operator==(const PinRef&) const = default;
};
size_t qHash(const PinRef& pin, size_t seed = 0);

struct Net {
    QUuid id;
    QString name;       // "SDA", or "Left/SDA" inside the block drawn as the box "Left"
    bool given = false; // the name is drawn; otherwise it is N1, N2, ...
    bool openMark = false; // a "not connected" mark stands on it
    QList<PinRef> pins;

    bool operator==(const Net&) const = default;
};

struct Circuit {
    QList<Component> components;
    QList<Block> blocks;
    QList<Page> pages; // in their order
    QList<Net> nets;   // as last worked out, for their ids and names: see connect()
    NetClasses classes;
    NumberingRule numbering;

    bool operator==(const Circuit&) const = default;
};

struct OpenPin {
    PinRef pin;
    bool marked = false; // as "not connected"
};
struct Finding { // something drawn that cannot mean anything
    enum Kind { Unclear, MarkInUse, SuppliesMeet, NoSymbol }; // of those the electrical check lists apart
    QUuid item;
    QString text;
    Kind kind = Unclear;
};
// A name as it stands on the pages, for the electrical check: once for each signal, and once for a block used several times.
struct DrawnName {
    QUuid net;   // null: a signal of a bus that no wire takes
    QUuid item;  // the first label or supply that says it
    QUuid block; // it stands in
    QString signal;
    int times = 1; // it is written
    std::optional<electrical::PinKind> supply; // of a supply or a ground: what its symbol's pin is
};
struct BusGap { // signals of a bus that no wire takes
    QUuid item; // the label of the bus
    QString bus;
    QStringList missing;
};
struct Connections {
    QList<Net> nets;
    QList<OpenPin> open; // pins with nothing on them, which are no nets
    QHash<QUuid, QUuid> replaced; // nets that are gone, and the one that has most of their pins now (null: none has)
    QList<Finding> findings;
    QMultiHash<QUuid, QUuid> wireNets; // a line may stand for several instances of one block
    std::vector<DrawnName> names;
    std::vector<BusGap> gaps;
};

// Works out what is connected with what: the same for the same drawing, whatever was there before. Only ids and the
// numbers of nets without a given name are taken from circuit.nets. A net of before lives on in
//   1. the net that has pins of it and its given name;
//   2. otherwise the one with most of its pins, the older net first when two claim the same;
//   3. without a pin in common: the one with its given name.
// So a net keeps its id while anything of it is left, and a name that moves to other pins leaves the id where it was:
// what the layout drew for these pins stays with them.
Connections connect(const Circuit& circuit, const PinSource& pins); // of the symbols the design keeps

const Component* component(const Circuit& circuit, const QUuid& id);
// Every real part: one in a block is there once for each use of the block. In the order they are drawn, those that are on
// no page after them.
struct PartUse {
    Path path;
    const Component* component = nullptr;
};
std::vector<PartUse> usesOf(const Circuit& circuit);
// "R1", or "Left/R1" in a block without a reference of its own.
QString referenceOf(const Circuit& circuit, const Component& component, const Path& path);
// Whether the block is `inner`, or has it inside: then it cannot be drawn in `inner`.
bool holds(const Circuit& circuit, const QUuid& block, const QUuid& inner);

inline constexpr int kCircuitSchema = 1;
nlohmann::json toJson(const Circuit& circuit);
Circuit circuitFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::board
