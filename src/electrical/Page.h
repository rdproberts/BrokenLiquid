#pragma once

// A page of a schematic: what is placed where, and which of it touches. The circuit of a board, the wiring of a
// machine and wiring diagrams all stand on it. Places are whole nanometres from the page's lower left corner,
// Y up, so that two things either meet or do not. Lists are Qt's, whose copies share what has not changed: a
// step of the undo history costs what it changed.

#include "drawing/SheetFormat.h"
#include "electrical/PinKind.h"
#include "planar/Point.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <nlohmann/json_fwd.hpp>

#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace bl::electrical {

using planar::Point;

// Pins of circuits stand on this grid: a tenth of an inch, the distance symbols have used since the first
// integrated circuits, so that a wire drawn on it meets the pins of every symbol.
inline constexpr std::int64_t kGrid = 2'540'000;
inline constexpr std::int64_t kPageLimit = 1'500 * planar::kPerMm; // the most a place may be from the corner

// Mirrored left to right first, then turned counterclockwise, then moved.
struct Pose {
    Point at;
    int turns = 0; // quarter turns, 0 to 3
    bool mirrored = false;

    Point apply(Point p) const;
    Point back(Point p) const; // the place that apply() takes there
    Pose apply(const Pose& pose) const; // that one first, then this
    bool operator==(const Pose&) const = default;
};
// Turns and mirrors about `middle`, which stays where it is.
Pose about(Point middle, int turns, bool mirrored = false);

enum class Side { Left, Right, Top, Bottom };
enum class PinShape { Line, Inverted, Clock, InvertedClock };

// What a symbol says of one pin. `at` is where wires meet it, in the symbol's own coordinates. Both drawings of a
// symbol (IEC and ANSI) have the same pins, so choosing the other style never changes a circuit.
struct Pin {
    QString number, name;
    PinKind kind = PinKind::Unspecified;
    Point at;
    Side side = Side::Left; // it sticks out of, so the way a wire leaves
    std::int64_t length = 0; // from `at` to the body
    PinShape shape = PinShape::Line;

    bool operator==(const Pin&) const = default;
};

// Where the pins of symbols come from.
class PinSource {
public:
    virtual ~PinSource() = default;
    // Of one unit, numbered from 1; none when there is no such symbol. They stay in place until the source changes.
    virtual std::span<const Pin> pins(const QString& symbol, int unit) const = 0;
};

// A text of a symbol ("reference", "value" or another field) that somebody put elsewhere. It turns with the symbol, but
// stays level. `at` is its end next to the symbol, or its middle when it stands above or below, and halfway up its
// letters, in the symbol's own coordinates: a longer value grows away from the symbol.
struct MovedText {
    QString field;
    Point at;
    Side side = Side::Right; // of the symbol, where it stands

    bool operator==(const MovedText&) const = default;
};

// One unit of a part (one of four gates, say) on the page.
struct PlacedSymbol {
    QUuid id, part;
    int unit = 1;
    Pose pose;
    QList<MovedText> texts; // the others are where the symbol has them, or beside it when that is taken

    bool operator==(const PlacedSymbol&) const = default;
};

// A straight piece of wire, or of a bus: several signals drawn as one line.
struct Line {
    QUuid id;
    Point from, to;
    bool bus = false;

    bool operator==(const Line&) const = default;
};

// Joins the lines that cross here.
struct Junction {
    QUuid id;
    Point at;

    bool operator==(const Junction&) const = default;
};

// A name on a wire or a bus. It holds on all pages of the circuit, or of the block it is in; one for its page alone names the
// same net as the others only where such a name stands on that page too. A port is a name that the block's box shows outside.
struct Label {
    QUuid id;
    Point at;
    QString text;
    int turns = 0;
    bool port = false;
    PinKind kind = PinKind::Unspecified; // of a port, for the checks
    bool onPage = false; // for this page alone; means nothing for a port

    bool operator==(const Label&) const = default;
};

// A supply or ground symbol: joins everything of its name, on all pages and in all blocks, labels too.
struct Supply {
    QUuid id;
    QString name, symbol;
    Pose pose; // the wire meets it at pose.at

    bool operator==(const Supply&) const = default;
};

// "Not connected": this pin is open on purpose.
struct OpenMark {
    QUuid id;
    Point at;

    bool operator==(const OpenMark&) const = default;
};

// A block of the circuit drawn as a box, whose pins are the block's ports.
struct BlockPin {
    QString name;
    Point at; // from the box's lower left corner

    bool operator==(const BlockPin&) const = default;
};
struct BlockUse {
    QUuid id, block;
    QString name; // unique among the boxes beside it
    Point at, size;
    QList<BlockPin> pins;

    bool operator==(const BlockUse&) const = default;
};

// The parts list of the circuit as a table. What it says and how large it is follows from the parts: see board/PartsTable.h.
struct PageTable {
    QUuid id;
    Point at; // its upper left corner

    bool operator==(const PageTable&) const = default;
};

// A border and title block of a page's own, from a template. Pages made together share it.
struct OwnFormat {
    std::shared_ptr<const drawing::SheetFormat> it; // null: the standard's

    bool operator==(const OwnFormat& o) const { return it == o.it || (it && o.it && *it == *o.it); }
};

struct Page {
    QUuid id;
    QString name;
    QUuid block; // the block it belongs to; null: the circuit itself
    drawing::Paper paper = drawing::Paper::A3;
    bool portrait = false;
    OwnFormat format;
    QList<PlacedSymbol> symbols;
    QList<Line> lines;
    QList<Junction> junctions;
    QList<Label> labels;
    QList<Supply> supplies;
    QList<OpenMark> openMarks;
    QList<BlockUse> uses;
    QList<PageTable> tables;

    bool operator==(const Page&) const = default;
};

// The signals a name stands for: "D[0..7]" is D0 to D7, "D[7..0]" the same from the other end, "SDA,SCL" both,
// "D[0..3],CS" five, "I2C{SDA SCL}" I2C.SDA and I2C.SCL; anything else is itself. At most kMostSignals. See BusName.h.
inline constexpr int kMostSignals = 1024;
QStringList signalsOf(const QString& name);
bool isBus(const QString& name); // stands for several, so it belongs on a bus

// Which things on a page touch.
//
// Lines are joined where something stands: the end of a line, a pin, a name, a supply, a junction. So a wire that ends
// on another is joined to it, and two that only cross are not. A "not connected" mark joins nothing. Wires and buses
// never join each other: a wire leaves a bus under the name of one of its signals. Names that stand for several
// signals belong to buses, all others, and all pins, to wires.
//
// Everything joined is one piece, counted from 0 for wires and for buses separately.
struct Joints {
    std::vector<int> lines, labels, supplies, openMarks; // by place in the page's lists: the piece it belongs to
    std::vector<std::vector<int>> pins, blockPins;       // by symbol or box, then by pin
    std::vector<int> wires, buses;                       // by piece: how many lines, names, supplies and box pins it has
};
using PinsOf = std::function<std::span<const Pin>(const PlacedSymbol&)>;
Joints jointsOf(const Page& page, const PinsOf& pinsOf);

// As in the files of circuits: places in millimetres, which are read back to the nanometre. What cannot be read
// throws std::runtime_error with the reason in plain words.
nlohmann::json toJson(const Page& page);
Page pageFrom(const nlohmann::json& j);

} // namespace bl::electrical
