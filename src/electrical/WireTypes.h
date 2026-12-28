#pragma once

// The kinds of wire and cable a design is made with: their sizes, colours and limits, tables of them as CSV files, and
// which colour goes with which kind of circuit.
//
// Data sheets differ in what they say, so everything but the name and the size may be unknown. Unknown is never a zero
// that somebody could take for a value.

#include <QList>
#include <QString>

#include <map>
#include <optional>

namespace bl::electrical {

// --- colours ---

enum class Colour { Black, Brown, Red, Orange, Yellow, Green, Blue, Violet, Grey, White, Pink, Gold, Turquoise, Silver };
inline constexpr int kColours = 14;

struct WireColour {
    Colour main = Colour::Black;
    std::optional<Colour> second; // the stripe

    bool operator==(const WireColour&) const = default;
};
inline constexpr WireColour kGreenYellow{Colour::Green, Colour::Yellow};

QString codeOf(const WireColour& colour); // the letters of IEC 60757: "BK", "GNYE"
QString nameOf(const WireColour& colour); // "Black", "Green/yellow"
std::optional<WireColour> wireColour(const QString& text); // "BK", "gnye", "WH/BN", "white-brown", "gray"
unsigned rgbOf(Colour colour); // 0xRRGGBB to draw it with, chosen by us

// --- sizes ---

// The copper's cross-section, kept in the unit it was given in.
struct WireSize {
    enum class Unit { Mm2, Awg };
    Unit unit = Unit::Mm2;
    double value = 0; // AWG 1/0 to 4/0 are 0 to -3

    // AWG 36 is 0.127 mm thick, AWG 4/0 0.46 inches, and the 39 steps between them are all the same factor.
    double mm2() const;
    double awg() const;            // between two sizes as a rule
    double copperDiameter() const; // of a single wire of this size; strands take a little more
    bool operator==(const WireSize&) const = default;
};
QString textOf(const WireSize& size); // "0.75 mm²", "22 AWG", "2/0 AWG"
std::optional<WireSize> wireSize(const QString& text); // also "0,75", "0.75mm2", "AWG22", "4/0"

// The smallest radius a cable may be bent to, along its middle line: a length, or so many times its diameter.
struct Bend {
    double value = 0;
    bool diameters = false;

    double mm(double diameter) const { return diameters ? value * diameter : value; }
    bool operator==(const Bend&) const = default;
};

// --- wires and cables ---

// What data sheets say of both.
struct SheetData {
    QString name;
    std::optional<double> diameter; // over all, mm; the largest one where a sheet gives a range
    std::optional<Bend> fixedBend;  // laid once
    std::optional<Bend> movingBend; // bent now and then
    std::optional<double> mass;     // kg per km, the same as g per metre
    std::optional<double> voltage;  // V, between two conductors
    std::optional<double> coldest, hottest; // °C, laid still
    QString source; // where the numbers come from

    bool operator==(const SheetData&) const = default;
};

struct WireType : SheetData {
    WireSize size;
    std::optional<WireColour> colour;    // where it comes in one only
    std::optional<double> resistance;    // ohm per km at 20 °C, the same as milliohm per metre

    bool operator==(const WireType&) const = default;
};

enum class Shield { None, Foil, Braid, FoilAndBraid };

struct Core {
    WireType wire; // its size and colour; the rest is seldom known
    QString number;
    int twist = 0; // cores with the same number, one after the other, are twisted together; 0: with none

    bool operator==(const Core&) const = default;
};
struct CableType : SheetData {
    QList<Core> cores;
    Shield shield = Shield::None;      // around all of them
    Shield twistShield = Shield::None; // around each pair
    std::optional<WireSize> drain;     // the bare wire that connects the shield
    std::optional<WireColour> jacket;

    bool operator==(const CableType&) const = default;
};

// What cannot be right, in plain words: more copper than fits in, a bend tighter than the cable is thick, and so on.
QStringList faultsOf(const WireType& type);
QStringList faultsOf(const CableType& type);

// --- tables ---

struct WireLibrary {
    QList<WireType> wires;
    QList<CableType> cables;

    const WireType* wire(const QString& name) const;
    const CableType* cable(const QString& name) const;
    void add(const WireLibrary& own); // in place of those with the same names
};

// CSV files with a line for each type. The first line names the columns, in any order; only Name and Size (of cables
// Name and Cores) must be there, and columns with other names are left alone. An empty cell means "not known".
//
//   Size              0.75 mm², 22 AWG
//   Diameter          mm, unless the cell or the column says otherwise: 0.063 in, 0.063", Diameter (in)
//   Colour, Jacket    BK, GNYE, white/brown
//   Fixed bend, Moving bend   6x (the diameter), 25 mm
//   Resistance (ohm/km), Mass (kg/km), Voltage (V), Coldest (°C), Hottest (°C), Source
//   Cores             7 x 0.75 mm²; 4 x 2 x 0.25 mm² for four pairs; 3 x 2.5 mm² + 2 x 0.5 mm²
//   Colours, Numbers, Core diameter   one for each core with blanks between them, "-" for none; or one for all
//   Shield, Pair shield   foil, braid, foil+braid
//   Drain             size of the drain wire
//
// Reading throws std::runtime_error with the line and the reason in plain words.
QByteArray wiresCsv(const QList<WireType>& types);
QByteArray cablesCsv(const QList<CableType>& types);
QList<WireType> wiresFrom(const QByteArray& csv);
QList<CableType> cablesFrom(const QByteArray& csv);

// The common ones that come with the program (resources/electrical/wires.csv and cables.csv), typed in by us from
// makers' data sheets. A start for a table of your own: check them against the sheet of what you buy.
const WireLibrary& standardWires();

// --- colour rules ---

enum class CircuitKind { Supply, Ground, Signal, Phase1, Phase2, Phase3, Neutral, ProtectiveEarth, ControlAc, ControlDc };
inline constexpr int kCircuitKinds = 10;
QString keyOf(CircuitKind kind);  // for files: "supply", "phase-1"
QString nameOf(CircuitKind kind); // "Supply", "Phase 1"
std::optional<CircuitKind> circuitKind(const QString& key);

struct ColourRules {
    QString name;
    QString source;
    std::map<CircuitKind, WireColour> colours; // a kind that is missing has no colour of its own

    std::optional<WireColour> colourOf(CircuitKind kind) const;
    bool operator==(const ColourRules&) const = default;
};
// Starting points and not standards: what has to be used depends on the country and the kind of machine.
const QList<ColourRules>& colourPresets();
QByteArray colourRulesCsv(const ColourRules& rules); // "Circuit,Colour"
ColourRules colourRulesFrom(const QByteArray& csv);  // throws like wiresFrom

} // namespace bl::electrical
