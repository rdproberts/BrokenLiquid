#pragma once

// Compares what was read from files with what they should hold, by area and by place. It knows neither boards nor the writers, and no
// writer knows it: one mistake must not be made on both sides.

#include "fabrication/read/Gerber.h"
#include "planar/Pieces.h"

#include <span>

namespace bl::fabrication::read {

// How wide a strip may be missing, or be too much, before two pictures are different. The number comes from arcs: in both pictures
// they are short straight lines, each up to 0.5 µm off, and that on both sides of a line.
inline constexpr Length kSame = 2'000;

struct Patch {
    bool missing = false; // otherwise it is too much
    Area area;            // what is left of it without a strip of half `same` along its edge
    Point at;             // well inside it
    Length width = 0;     // where it is widest
};
struct Patches {
    std::vector<Patch> all; // the largest first
    int count = 0;          // also of those that are not in the list
};
Patches patchesBetween(const Area& wanted, const Area& made, Length same = kSame, std::size_t most = 100);
bool isSame(const Area& wanted, const Area& made, Length same = kSame);

// How a picture lies that is right in itself: first mirrored left to right, then turned anticlockwise, then moved.
struct Lie {
    bool mirrored = false;
    int quarters = 0;
    Point by;
    bool isPlain() const { return !mirrored && quarters == 0 && by == Point{}; }
};
// How the wanted picture would have to be laid to get what was made; none: it is another picture.
std::optional<Lie> lieOf(const Area& wanted, const Area& made, Length same = kSame);

// A hole: round where both ends are the same, otherwise a slot.
struct Bore {
    Point from, to;
    Length size = 0;
    bool plated = false;
};
struct BoreFault {
    enum class Kind { Missing, TooMany, Moved, Size, Plating };
    Kind kind = Kind::Missing;
    int wanted = -1, made = -1; // by their places in the two lists; -1: there is none
    Length by = 0;              // how far it has moved
};
std::vector<BoreFault> boreFaults(std::span<const Bore> wanted, std::span<const Bore> made, Length same = kSame);
std::optional<Lie> lieOf(std::span<const Bore> wanted, std::span<const Bore> made, Length same = kSame);
std::vector<Bore> boresOf(const Plot& plot); // plated only where the file says so

// Which copper is joined: what touches on a layer, and what plated holes join from layer to layer.
class Joined {
public:
    Joined(std::vector<planar::Pieces> layers, std::span<const Bore> bores);
    int at(int layer, Point p) const; // the same number for what is joined; -1: there is no copper
    const planar::Pieces& pieces(int layer) const { return m_layers[static_cast<std::size_t>(layer)]; }

private:
    int find(int i) const;
    std::vector<planar::Pieces> m_layers;
    std::vector<int> m_first; // of each layer, the number of its first piece
    mutable std::vector<int> m_up;
};

// What lies within the middle of the lines of a plot, as the edge of a board is drawn.
struct Within {
    Area area;
    std::optional<Point> open; // where a line ends and none goes on
};
Within withinLines(const Plot& plot, Length same = kSame);

Point insideOf(const Area& area); // a place in it, away from its edge where it can be; of an empty one 0, 0

} // namespace bl::fabrication::read
