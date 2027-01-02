#pragma once

// The layout of a board: its layers, where the parts stand, and the copper between them. Whole nanometres, Y up, seen from
// above. What follows from it and the circuit together (pads and their nets, what is still open) is worked out elsewhere:
// see Parts and Continuity. Copies share what has not changed.

#include "board/Circuit.h"
#include "board/Footprint.h"
#include "core/SharedMap.h"

#include <QColor>
#include <QMap>

#include <algorithm>
#include <memory>

namespace bl::board {

// The furthest anything may be from the origin. It leaves room for the parts that stand there: areas end at planar::kLimit.
inline constexpr Length kBoardLimit = 800 * planar::kPerMm;

// --- layers --------------------------------------------------------------------------------------------

struct Sheet { // of what the board is made of
    QString material;
    Length thickness = 0;

    bool operator==(const Sheet&) const = default;
};

// From the top down, as the finished board has them.
struct Stack {
    QList<Length> copper; // thickness of each layer: one to kMostCopper
    QList<Sheet> between; // under each layer of copper but the last; with one layer, the board itself
    Length topMask = 0, bottomMask = 0; // thickness; 0: left bare
    bool onlyBottom = false;            // a single layer of copper is the bottom one
    bool openVias = false;              // free of solder mask, on both sides; otherwise it covers them
    QColor maskColor{0x1f, 0x6e, 0x45}, printColor{0xf2, 0xf3, 0xee}; // of the solder mask, and of the print on it

    Length thickness() const;
    bool operator==(const Stack&) const = default;
};
// A usual board of 1.6 mm. Two and four layers are close to what most makers have on offer; the others only share the
// thickness out. A maker's own numbers go in their place.
Stack stackOf(int copperLayers);

QList<Layer> copperLayers(const Stack& stack); // from the top
QList<Layer> allLayers(const Stack& stack);    // as one goes through the board from above, and the outline
int copperIndex(const Stack& stack, Layer layer); // among copperLayers(); -1: this board has none of that kind

// --- parts ---------------------------------------------------------------------------------------------

// Where a footprint stands. On the bottom it is first mirrored left to right, then turned, then moved.
struct Place {
    Point at;
    double angle = 0.0; // degrees, 0 to 360, counter-clockwise as seen from above, on both sides
    bool bottom = false;

    // Something of a footprint as it is on the board. Texts on a bottom layer are drawn mirrored, for those who look at it
    // from below; their angle is that of the mirrored text.
    Point apply(Point p) const;
    Pad apply(const Pad& pad) const;
    Print apply(const Print& print, int copperLayers) const;

    bool operator==(const Place&) const = default;
};
double turnOf(double degrees); // from 0 up to 360

// What the circuit said of a part when the board last took it over: see Taken.h and LayoutUpdate.h.
struct TakenPad {
    QString pin; // empty: it is joined to nothing
    QUuid net;

    bool operator==(const TakenPad&) const = default;
};
struct TakenPart {
    QString reference, value;
    QString footprint;                      // its name
    std::shared_ptr<const Footprint> shape; // null: it has none
    QList<TakenPad> pads;                   // of its shape, in the same order

    bool operator==(const TakenPart& o) const;
};

struct Placement {
    QUuid id;
    Path path; // with `component`: one real part, see usesOf(). It may be gone from the circuit
    QUuid component;
    Place place;
    bool locked = false;
    std::shared_ptr<const TakenPart> taken; // null: what the circuit says now, until settle()
    std::optional<PrintText> referenceText, valueText; // in place of those of the footprint, and placed in it as they are

    bool operator==(const Placement& o) const;
};

// --- copper --------------------------------------------------------------------------------------------
// Each piece belongs to a net of the circuit. Without one it is joined to nothing, and everything keeps away from it.

struct Track { // round at both ends
    QUuid id, net;
    Layer layer;
    Length width = 200'000;
    Point from, to;
    std::optional<Point> over; // a point on the way, for an arc
    bool locked = false;
    bool overrideRule = false; // drawn with the rules switched off, where it breaks one

    bool operator==(const Track&) const = default;
};
struct Via { // through the whole board
    QUuid id, net;
    Point at;
    Length size = 600'000, hole = 300'000;
    bool locked = false;
    bool overrideRule = false; // as of a track

    bool operator==(const Via&) const = default;
};

// A closed outline of straight sides and arcs, by its corners.
struct Contour : QList<Point> {
    QMap<int, Point> bends; // a point on the way of an arc, by the number of the corner the side begins at

    Contour() = default;
    Contour(QList<Point> corners) : QList<Point>(std::move(corners)) {}
    Contour(std::initializer_list<Point> corners) : QList<Point>(corners) {}
    bool operator==(const Contour& o) const { return std::ranges::equal(*this, o) && bends == o.bends; }
};
std::vector<Point> along(const Contour& contour); // all the way round: arcs as those of tracks
planar::Area areaOf(const Contour& contour);

enum class PadJoin { Spokes, Solid, None };
inline constexpr Length kEveryIsland = 1; // the smallest there is
struct CopperArea { // filled round everything that is not of its net: see Filling.h
    QUuid id, net;
    Layer layer;
    Contour outline;                // the only thing that says where it is; or, instead of it:
    std::optional<Length> fromEdge; // this far inside the edge of the board, whatever shape the board gets later
    QList<Contour> cuts;            // pieces cut out of it
    Length distance = 0;            // at least, from copper and holes that are not of its net; the rules may ask for more
    Length narrowest = 200'000;     // of the copper that may be left
    PadJoin pads = PadJoin::Spokes, holes = PadJoin::Spokes, vias = PadJoin::Solid; // small parts, pads with a hole, vias
    // Our own start values, for each area to be changed: wide enough for the current of a signal, thin enough to solder.
    int spokes = 4;
    Length spokeWidth = 300'000, spokeGap = 300'000;
    double spokeAngle = 0.0;     // of the first, degrees, as the pad is turned
    int fewestSpokes = 2;        // a pad with fewer is told
    Length smallestIsland = 0;   // square root of the area in which nothing is joined and which still stays; 0: none does
    int order = 0;               // where two meet, the lower one keeps away; of equal ones, the larger
    bool locked = false;

    bool operator==(const CopperArea&) const = default;
};

// Where copper is: the points a track goes through, straight from one to the next. An arc is never further than half a
// micrometre from them.
std::vector<Point> along(const Track& track);
struct TrackArc { // round `centre` from the start of the track
    Point centre;
    double sweep = 0.0; // radians, counter-clockwise
};
std::optional<TrackArc> bendOf(const Track& track); // none: it is straight
bool isOnBoard(const Track& track); // all the way within kBoardLimit
planar::Area copperOf(const Track& track);
planar::Area copperOf(const Via& via);
inline Length openingOf(const Via& via) { return via.size + 2 * kMaskGrowth; } // its diameter in the solder mask, where vias are open

// --- the rest ------------------------------------------------------------------------------------------

struct Drawing { // a text, a line, an arc or an area on any layer; on copper it is joined to nothing
    QUuid id;
    Print print;
    bool locked = false;
    bool negative = false; // it is no copper: it is cut out of the copper areas of its layer
    Length freeRing = 0;   // round an alignment mark: free of copper and mask

    bool operator==(const Drawing&) const = default;
};

struct KeepOut { // drawn in a sketch of its own, with the same id: see Form.h
    QUuid id;
    QString name;         // of the sketch
    QList<Point> outline; // worked out from the sketch
    QList<Layer> layers; // of copper; those outside also stand for their side of the board. None: all
    bool tracks = true, vias = true, areas = true, parts = true;
    Length height = 0;   // parts up to this height may stand there after all
    bool locked = false;

    bool operator==(const KeepOut&) const = default;
};

// A net of the board that the circuit calls something else now, or has no more.
struct TakenNet {
    QUuid id;
    QString name;
    QString byHand;     // the class somebody gave it
    QList<QUuid> heirs; // of one that is gone: the nets its pins are on now

    bool operator==(const TakenNet&) const = default;
};

struct Layout {
    Stack stack = stackOf(2);
    Point origin; // places are told from here, and the grid goes through it
    SharedMap<Placement> placements;
    SharedMap<TakenNet> nets; // only those that are different: all others are as the circuit has them
    QList<QUuid> unclear;     // copper that an update left as it was, because it leads to several nets or to none; in order
    SharedMap<Track> tracks;
    SharedMap<Via> vias;
    SharedMap<CopperArea> areas;
    SharedMap<Drawing> drawings;
    SharedMap<KeepOut> keepOuts;

    bool operator==(const Layout&) const = default;
};

inline constexpr int kLayoutSchema = 1;
nlohmann::json toJson(const Layout& layout);
Layout layoutFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::board
