#pragma once

#include "planar/Point.h"

#include <span>
#include <vector>

namespace bl::planar {

using Length = std::int64_t;
inline constexpr Length kLimit = 1000 * kPerMm;
using Ring = std::vector<Point>; // last point connects to first
enum class Corner { Round, Square, Cut };

struct Bounds {
    Point low{kLimit, kLimit}, high{-kLimit, -kLimit};
    bool empty() const { return low.x > high.x; }
    bool contains(Point p) const;
    void add(Point p);
};

// Canonical boundaries, with material on the left. See ADR 0016.
class Area {
public:
    Area() = default;
    explicit Area(Ring ring);
    static Area clean(std::span<const Ring> rings); // even-odd fill
    static Area join(std::span<const Area> areas);
    static Area rectangle(Point low, Point high, Length radius = 0);
    static Area circle(Point centre, Length radius);
    static Area track(Point start, Point end, Length halfWidth);
    // Equal ends give a complete turn.
    static Area arcTrack(Point centre, Point start, Point end, bool clockwise, Length halfWidth);

    const std::vector<Ring>& rings() const { return m_rings; }
    bool empty() const { return m_rings.empty(); }
    bool operator==(const Area&) const = default;
    double area() const; // square nm
    Bounds bounds() const;
    bool contains(Point point) const; // includes the boundary
    double distance(const Area& other) const; // nm, infinity for the empty set

    Area moved(Point by) const; // much quicker than making it again
    Area joined(const Area& other) const;
    Area subtract(const Area& other) const;
    Area subtract(std::span<const Area> others) const; // which may overlap: quicker than joining them first
    Area intersect(const Area& other) const;
    Area exclusiveOr(const Area& other) const;
    Area offset(Length distance, Corner corner = Corner::Round) const;

private:
    friend class Fill;
    friend class Pieces;
    enum class Op { EvenOdd, Union, Subtract, Intersection, Xor, Positive };
    static Area combine(std::span<const Ring> first, std::span<const Ring> second, Op op);
    std::vector<Ring> m_rings;
};

} // namespace bl::planar
