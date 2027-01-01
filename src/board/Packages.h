#pragma once

// Footprints worked out from the dimensions a data sheet gives. Pin 1 is at the upper left, and the numbers go round
// counter-clockwise, seen from above.
//
// The pads follow from three lengths and their tolerances, as described in the slides "Principles of Land Pattern
// Design" by Dieter Bergman (IPC, 2004): from the outside of one row of pads to the outside of the other, from inside to
// inside, and across a pad. Each is the lead at its least favourable size, with room for solder at its toe, heel and
// sides, and the root of the sum of squares of all tolerances.

#include "board/Footprint.h"

#include <array>

namespace bl::board {

struct Range { // mm, as a data sheet gives it; one number: exact
    double least = 0.0, most = 0.0;

    Range() = default;
    Range(double exact) : least(exact), most(exact) {}
    Range(double from, double to) : least(from), most(to) {}
    bool given() const { return least != 0.0 || most != 0.0; }
    double middle() const { return 0.5 * (least + most); }
    double spread() const { return most - least; }
    bool operator==(const Range&) const = default;
};

enum class PackageKind {
    Chip,         // resistors and capacitors with metal ends
    Moulded,      // two flat leads bent inwards under the body: diodes, tantalum capacitors
    SmallOutline, // leads on two sides
    Quad,         // leads on four sides
    NoLeadTwo,    // contacts under the edges, on two sides
    NoLeadFour,   // and on four
    BallGrid,
    DualInLine, // leads in holes, in two rows
    Header,     // pins in holes, in one row or more; numbered row by row
    Upright,    // a cylinder that stands on two round leads
    Lying,      // a cylinder with a lead at each end, bent down into the board
};
inline constexpr int kPackageKinds = 11;

// Of the kinds with leads that are soldered to the surface and leave the body at its sides.
enum class LeadForm {
    Bent, // gull wings; on `Moulded` inwards, under the body
    Flat, // straight out, at the height of the board
    J,    // rolled in under the body
};

// "Across" is from the row with pin 1 to the row opposite, "along" is along these rows. What a kind does not need stays
// empty; see fieldsOf.
struct Package {
    QString name;
    PackageKind kind = PackageKind::Chip;
    LeadForm lead = LeadForm::Bent;
    int pins = 2;            // places for them, with those left empty (see `without`) and not the thermal pad
    int pinsAcross = 0;      // on the upper side of a quad, when not a quarter; columns of a ball grid or header
    double pitch = 0.0;      // from pin to pin
    Range span;              // from the ends of the leads on one side to the ends on the other; in holes: from row to row
    Range spanAlong;         // for a quad that is not square
    Range foot;              // length of the part of a lead that is soldered; of a chip's metal end
    Range leadWidth;         // width of a chip; diameter of a ball or a round lead
    Range leadThickness;     // empty, for leads in holes: round, or square for headers; for others: as it usually is
    Range bodyAcross, bodyAlong, height; // height: from the board to the top
    Range thermalAcross, thermalAlong;   // pad under the body, which gets the number after the last
    Range tab;               // width of one wide lead that takes the whole side opposite, with the last number
    QStringList without;     // places with no lead or ball, by the number they would have
    bool closeUp = true;     // whether the leads after such a place move up a number. Balls never do
    bool polarised = false;  // a chip or cylinder that needs a mark; two moulded leads always get one

    bool operator==(const Package&) const = default;
};
nlohmann::json toJson(const Package& package); // only what is not as usual
Package packageFrom(const nlohmann::json& j);  // throws std::runtime_error with the reason

struct PackageField {
    Range Package::*range;
    QString name;
    bool needed;
};
QList<PackageField> fieldsOf(PackageKind kind);

enum class Density { Compact, Normal, Generous };

// The table people can change: how much solder there should be, and what is taken as given.
struct LandRules {
    enum Lead { Gull, FineGull, ChipEnd, SmallChipEnd, Bottom, Inward, Ball, InHole, Rolled, FlatOut };
    static constexpr int kLeads = 10;
    struct Goals { // mm
        double toe, heel, side, courtyard;
    };
    using Row = std::array<Goals, 3>; // by density
    // From the slides named above, except: small chips (ours, so that 0402 and 0201 agree with the pads resistor makers
    // publish), balls and leads in holes (a guess of ours; only the courtyard counts), flat leads (a guess: as gull
    // wings, with no heel to solder).
    std::array<Row, kLeads> goals{{
        {{{0.2, 0.2, 0.03, 0.05}, {0.5, 0.35, 0.05, 0.25}, {0.8, 0.5, 0.05, 0.5}}},   // gull wings
        {{{0.2, 0.2, 0.0, 0.05}, {0.5, 0.2, 0.0, 0.25}, {0.8, 0.2, 0.0, 0.5}}},       // with a pitch up to finePitch
        {{{0.2, 0.0, 0.0, 0.05}, {0.4, 0.0, 0.0, 0.25}, {0.6, 0.0, 0.0, 0.5}}},       // ends of chips
        {{{0.1, 0.0, 0.0, 0.05}, {0.2, 0.0, 0.0, 0.15}, {0.3, 0.0, 0.0, 0.25}}},      // shorter than smallChip
        {{{0.0, 0.0, 0.0, 0.05}, {0.1, 0.1, 0.1, 0.1}, {0.2, 0.2, 0.2, 0.25}}},       // contacts under the body
        {{{0.0, 0.2, 0.1, 0.05}, {0.1, 0.5, 0.1, 0.25}, {0.1, 1.0, 0.1, 0.5}}},       // bent inwards
        {{{0.0, 0.0, 0.0, 0.25}, {0.0, 0.0, 0.0, 0.5}, {0.0, 0.0, 0.0, 1.0}}},        // balls
        {{{0.0, 0.0, 0.0, 0.1}, {0.0, 0.0, 0.0, 0.25}, {0.0, 0.0, 0.0, 0.5}}},        // in holes
        {{{0.4, 0.2, 0.0, 0.2}, {0.6, 0.2, 0.05, 0.8}, {0.8, 0.2, 0.1, 1.5}}},        // J: its heel is outside, its toe inside
        {{{0.2, 0.0, 0.0, 0.05}, {0.5, 0.0, 0.05, 0.25}, {0.8, 0.0, 0.05, 0.5}}},     // flat
    }};
    double finePitch = 0.625, smallChip = 1.5;
    double boardTolerance = 0.1, placing = 0.1; // where the pads are, and where the part is put: our guess
    double gap = 0.2;                           // left between pads, whatever the solder would like
    double corner = 0.25, cornerMost = 0.25;    // radius: share of a pad's shorter side, and mm
    double ballShare = 0.8;                     // width of the pad for a ball: 20 to 25% less, say the same slides
    // Makers of chips ask for paste on 50 to 80% of a thermal pad, in several windows so that gas can leave.
    double pasteShare = 0.65, pasteWindow = 1.7; // the second: from window to window, at most
    // Leads in holes, by density. A guess of ours.
    std::array<double, 3> holeRoom{0.15, 0.2, 0.25}; // more than the lead's greatest diagonal
    std::array<double, 3> ring{0.25, 0.3, 0.35};     // copper round the hole
    double printWidth = 0.12, printGap = 0.2;        // from the pads
};
// Of what is printed round every part, in mm.
namespace printed {
inline constexpr double kDot = 0.3, kTextHeight = 1.0, kTextWidth = 0.15, kNoteWidth = 0.1;
}
nlohmann::json toJson(const LandRules& rules);
LandRules landRulesFrom(const nlohmann::json& j); // what is missing stays as above; throws std::runtime_error

// Throws std::runtime_error with the reason in plain words when the dimensions cannot be right.
Footprint footprintOf(const Package& package, Density density = Density::Normal, const LandRules& rules = {});

// Where the leads are: what the footprint and the 3D body (PackageForm.h) have in common.
struct LeadPlace {
    enum class Role { Lead, Tab, Thermal };
    QString number;            // of its pad
    double x = 0.0, y = 0.0;   // mm: the middle of its pad
    double angle = 0.0;        // degrees: the way it points, away from the body
    Role role = Role::Lead;
};
std::vector<LeadPlace> leadsOf(const Package& package); // throws like footprintOf

// "A", "B", ... "Y", "AA", without the letters that are easily mistaken: I, O, Q, S, X and Z. Row 1 is "A".
QString ballRow(int row);

} // namespace bl::board
