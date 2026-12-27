#pragma once

// 2D sketch data model (PLAN.md 6.6). Plain value types so a whole sketch can be copied into an
// undo snapshot. Coordinates are in mm in the sketch plane; angles in radians.
//
// Geometry is point-based: a line owns two points, a circle owns its centre (plus a radius), an
// arc owns centre, start and end points (counter-clockwise from start to end; the radius is the
// start-centre distance and the solver keeps the end on the same circle), a spline owns the points
// that define it (its control points, or the points it passes through). Relations between curves
// therefore mostly become relations between points, and "coincident" is just two points held
// together.

#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bl::sketch {

using Id = int; // unique within a sketch, never reused

struct P2 {
    double x = 0.0, y = 0.0;
    bool operator==(const P2&) const = default;
};

inline P2 operator+(P2 a, P2 b) { return {a.x + b.x, a.y + b.y}; }
inline P2 operator-(P2 a, P2 b) { return {a.x - b.x, a.y - b.y}; }
inline P2 operator*(P2 a, double k) { return {a.x * k, a.y * k}; }

enum class CurveType { Line, Circle, Arc, Spline, Ellipse, Conic };

struct Point {
    Id id = 0;
    double x = 0.0, y = 0.0;
    int number = 0;      // per-kind creation count for the display name ("Point4")
    Id owner = 0;        // curve that owns this point (0: a standalone sketch point)
    bool fixed = false;  // not moved by the solver (the sketch origin, converted model geometry)
    bool construction = false;

    bool operator==(const Point&) const = default;
};

struct Curve {
    Id id = 0;
    CurveType type = CurveType::Line;
    int number = 0;      // per-kind creation count ("Line3", "Arc1")
    Id p1 = 0, p2 = 0;   // line endpoints / arc start and end / an open spline's first and last point
                         // / a partial ellipse's start and end / a conic's ends
    Id center = 0;       // circle, arc and ellipse
    double radius = 0.0; // circle only; an arc's radius follows its points
    bool construction = false;

    // Splines. `points` are the control points in order or, with `fit`, the points the curve passes
    // through. An open spline runs from points.front() (p1) to points.back() (p2); a closed one is
    // periodic and has no ends (p1 = p2 = 0). A fit spline's end may have a tangent handle: a point
    // that sets the direction and pull of the curve where it leaves that end (0: none, the end
    // tangent follows the points). `knots`: a control spline's knot vector (clamped, points.size()
    // + degree + 1 values); empty means evenly spaced. A closed control spline with knots is not
    // periodic but a clamped loop, its last point on its first (a letter's outline).
    //
    // Ellipses: `points` are the ends of the major and the minor half axis, at right angles; a
    // partial ellipse runs counter-clockwise from p1 to p2, a whole one has none (p1 = p2 = 0).
    // Conics: `points` is the apex, where the tangents at p1 and p2 meet; `rho` (0 to 1) how far the
    // curve swells towards it: below 0.5 an ellipse's arc, 0.5 a parabola, above a hyperbola's.
    std::vector<Id> points;
    int degree = 0;
    bool fit = false;
    bool closed = false;
    Id startHandle = 0, endHandle = 0;
    std::vector<double> knots;
    double rho = 0.5;
    // A letter's outline of this text (see Text): its points are fixed, the text places them.
    Id text = 0;
    // Of files made before walls were also divided where a spline starts to bend more sharply: what is built on it
    // names the walls it had then, so they stay those between its corners.
    bool cornersOnly = false;

    bool operator==(const Curve&) const = default;
};

// Every point a curve owns, each once: centre, ends, then a spline's points and handles. The order
// is the order of a Fix relation's anchors.
std::vector<Id> pointsOf(const Curve& c);
// Does the curve have two ends (lines, arcs, open splines)? Circles and closed splines do not.
inline bool hasEnds(const Curve& c) { return c.p1 != 0 && c.p2 != 0; }
// Circles and arcs.
inline bool isRound(const Curve& c) { return c.type == CurveType::Circle || c.type == CurveType::Arc; }
// Curves drawn by a B-spline (sketch/Spline.h): splines, ellipses and conics.
inline bool isFreeform(const Curve& c) {
    return c.type == CurveType::Spline || c.type == CurveType::Ellipse || c.type == CurveType::Conic;
}

// Sketch text (PLAN.md 12.1). The outlines of its letters, worked out from a font when the text is
// made or changed (kernel/Fonts.h), are kept with it, so a sketch reads the same where the font is
// not installed. In the sketch they are curves of their own (Curve::text): control splines that
// close on themselves, their points fixed, put in place by the text from where it starts and at
// its angle, or along a line or an arc.
struct TextContour {
    int degree = 1;        // 1 to 3
    std::vector<P2> poles; // Bezier pieces end to end, round to the start: pieces * degree + 1
    bool operator==(const TextContour&) const = default;
};
struct Glyph {
    double x = 0.0, y = 0.0; // where it stands: along its line, and how far that line is below the first
    double advance = 0.0;    // how far on the next letter stands
    std::vector<TextContour> contours; // mm, from where it stands
    bool operator==(const Glyph&) const = default;
};
enum class TextAlign { Start, Middle, End };
struct Text {
    Id id = 0;
    int number = 0;
    std::string text, font;
    bool bold = false, italic = false;
    double height = 5.0;  // capital letters' height, mm
    Id anchor = 0;        // a point of its own where it starts, or 0 if it follows `along`
    double angle = 0.0;   // of its lines, radians
    Id along = 0;         // a line it follows from its start, letters on its left; or an arc it
                          // follows clockwise from its end, letters outside
    bool flip = false;    // along the line from its end; round the arc the other way, inside
    TextAlign align = TextAlign::Start; // its lines, about the anchor or along the curve
    bool construction = false;
    std::vector<Glyph> glyphs;
    std::vector<Id> curves; // made from the glyphs' contours, in order

    bool operator==(const Text&) const = default;
};

// Sketch patterns (PLAN.md 12.1): copies of some curves and points in rows along one or two
// directions, or round a centre. The solver holds each copy to its seed, moved along or turned about
// the centre, so the seed's relations and dimensions shape every copy and the copies add no freedom
// of their own. Otherwise copies are ordinary curves that relations and features can use.
enum class PatternKind { Linear, Circular };
struct PatternCopy {
    int i = 0, j = 0;      // which instance: along the first and the second direction, or round
    std::vector<Id> items; // the copy of each seed, in the order of the seeds
    bool operator==(const PatternCopy&) const = default;
};
struct Pattern {
    Id id = 0;
    int number = 0;
    PatternKind kind = PatternKind::Linear;
    std::vector<Id> seeds; // curves and sketch points
    // Linear: `count` in a row `spacing` apart along the first direction (the seed's place counted),
    // and `count2` such rows `spacing2` apart along the second. A direction follows a line, from its
    // first point to its second, or with none is at its angle. Negative spacing runs the other way.
    Id along = 0, along2 = 0;
    double angle = 0.0, angle2 = 1.5707963267948966;
    double spacing = 10.0, spacing2 = 10.0;
    int count = 3, count2 = 1;
    // Circular: `count` places round `center` (the seed's counted) over `sweep` radians, counter-
    // clockwise (negative: clockwise); a whole turn spaces them evenly round it.
    Id center = 0;
    double sweep = 6.283185307179586;
    std::vector<std::pair<int, int>> skip; // instances left out
    std::vector<PatternCopy> copies;       // every other instance

    bool operator==(const Pattern&) const = default;
};
// How many instances along each direction (a circular pattern has one row), the seed's included.
inline int patternRows(const Pattern& p) { return p.kind == PatternKind::Linear ? p.count2 : 1; }
// The most places a pattern may have; whether its counts are in range. One place is the seeds alone, as a count
// worked out by an equation can come to.
constexpr int kMaxPatternPlaces = 10000;
inline bool countsFit(const Pattern& p) {
    return p.count >= 1 && patternRows(p) >= 1 &&
           static_cast<long long>(p.count) * patternRows(p) <= kMaxPatternPlaces;
}
// The angle between neighbouring places of a circular pattern (0 for a linear one).
double patternStep(const Pattern& p);

enum class ConstraintType {
    // Relations
    Coincident,    // point, point
    Horizontal,    // line | point, point
    Vertical,      // line | point, point
    Parallel,      // line, line
    Perpendicular, // line, line
    Collinear,     // line, line
    Equal,         // line, line (length) | circle/arc, circle/arc (radius)
    Tangent,       // line, circle/arc | circle/arc, circle/arc
    Concentric,    // circle/arc, circle/arc | arc, arc with variant 1: only level with each other along the
                   // first one's chord (an offset arc whose neighbours hold the rest)
    Midpoint,      // point, line
    PointOnCurve,  // point, line/circle/arc
    Symmetric,     // two points, lines or rounds (circles, arcs), line (mirror axis)
    Fix,           // point (held at fx, fy) | curve (all its points; circle radius too)
    // Dimensions (value in mm, or radians for Angle)
    Distance,           // point, point | line (length) | point, line | line, line (parallel) |
                        // circle/arc, circle/arc (the gap between concentric ones)
    HorizontalDistance, // point, point
    VerticalDistance,   // point, point
    Angle,              // line, line
    Radius,             // circle/arc
    Diameter,           // circle/arc
    // Relations added later (after the dimensions, so the numbering of the others stays)
    Curvature, // curve, curve meeting end to end, one of them a spline, conic or partial ellipse:
               // tangent there, and bending alike (G2)
};

bool isDimension(ConstraintType type);
const char* typeName(ConstraintType type); // "Coincident", "Distance", ...

struct Constraint {
    Id id = 0;
    ConstraintType type = ConstraintType::Coincident;
    int number = 0;        // per-kind creation count ("D2" for dimensions, "Horizontal3")
    std::vector<Id> refs;  // points and curves, in the order listed above
    double value = 0.0;    // dimensions
    bool driving = true;   // false: a driven (reference) dimension that only reports a value
    int variant = 0;       // Tangent of two circles/arcs: 0 = outside, 1 = inside;
                           // Angle: 0 = between the line directions, 1 = its supplement;
                           // Symmetric: 1 = only "p-q at right angles to the axis" (a mirrored
                           // arc's end, which its circle already holds at the right distance)
    Id with = 0;           // a dimension that has the value of this one: those of the other sides of an offset
    std::vector<double> anchor;         // Fix: the held coordinates (x, y per point; then radius)
    double labelX = 0.0, labelY = 0.0;  // dimension text position (sketch coordinates)

    bool operator==(const Constraint&) const = default;
};

class Sketch {
public:
    Sketch(); // creates the fixed origin point

    Id origin() const { return m_origin; }

    Id addPoint(double x, double y);
    Id addLine(double x1, double y1, double x2, double y2);
    Id addCircle(double cx, double cy, double r);
    // Counter-clockwise arc from start to end around the centre. The end point is moved onto the
    // circle through the start point if needed.
    Id addArc(double cx, double cy, double sx, double sy, double ex, double ey);
    // Spline through the points (`fit`) or with them as control points; `degree` 1 to 5 (fit splines
    // use 3 or 5). A closed spline needs at least three points, an open one two. Returns 0 if the
    // points do not make a spline.
    Id addSpline(const std::vector<P2>& points, bool fit, int degree = 3, bool closed = false);
    // Gives a fit spline's start or end a tangent handle, placed where the curve already leaves that
    // end. Returns the handle (the existing one if there is one), or 0 if the curve has no such end.
    Id addHandle(Id spline, bool atEnd);
    // Ellipse round `center`: `major` the end of one half axis, `minor` the length of the other.
    // With `start` and `end`, only the part counter-clockwise from the one to the other (each put on
    // the ellipse where the ray from the centre through it meets it). Returns 0 if it has no size.
    Id addEllipse(P2 center, P2 major, double minor, const P2* start = nullptr, const P2* end = nullptr);
    // Conic from `start` to `end`, tangent there to the lines to `apex`; rho between 0 and 1.
    // Returns 0 if the three points are in a line.
    Id addConic(P2 start, P2 apex, P2 end, double rho = 0.5);
    // A text as `spec` says (its words, font, height, glyphs, angle, alignment, `along`), starting
    // at `at` unless it follows a line or an arc. Returns 0 if `along` is neither.
    Id addText(Text spec, P2 at = {});
    // New outlines for a text whose words, font or height changed: its curves are made again (with
    // new ids; relations to the old ones go).
    void setGlyphs(Id text, std::vector<Glyph> glyphs);
    // Puts a text's curves where its anchor, or the curve it follows, now says. The solver does
    // this for every text after a solve.
    void placeText(Id text);
    void placeTexts();
    // A pattern of `spec.seeds` as `spec` says, with its copies made. Seeds that cannot be copied (a
    // text's curves, the origin, points of curves) are dropped. Returns 0 if none is left, the
    // pattern has no other instance, `along` is not a line or `center` not a point.
    Id addPattern(Pattern spec);
    // Brings a pattern's copies in line with its seeds, counts and skipped instances: missing ones
    // are made where the pattern puts them, those no longer wanted go, and a copy whose seed changed
    // shape (a circle trimmed to an arc, a spline given a point) is made again. The solver does this
    // for every pattern before a solve.
    void updatePattern(Id pattern);
    void updatePatterns();
    // Gives the dimensions that go with another (Constraint::with) its value; when that one is gone, the next takes
    // its place. Before every solve.
    void followDimensions();
    // Where the instance (i, j) of a pattern puts a point of its seeds, with the pattern's line and
    // centre where they are now.
    P2 patternPlace(const Pattern& p, int i, int j, P2 at) const;
    // The pattern a curve or point is a copy in (one of a copy curve's own points counts), and which
    // instance: nullptr if it is none.
    const Pattern* copyOf(Id id, int* i = nullptr, int* j = nullptr) const;
    // A point of a letter's outline: not one to show, pick or snap to (the text's anchor is).
    bool isLetterPoint(const Point& p) const {
        const Curve* c = p.owner ? curve(p.owner) : nullptr;
        return c && c->text;
    }
    Id addConstraint(Constraint c); // assigns the id
    // Convenience: a relation with its details filled in from the current geometry (Fix anchors,
    // tangent side). Returns 0 if the references do not suit the relation.
    Id addRelation(ConstraintType type, std::vector<Id> refs);
    // A dimension; without a value it takes the current measured value.
    Id addDimension(ConstraintType type, std::vector<Id> refs, std::optional<double> value = std::nullopt);

    // Removes a point, curve (and its own points), text (and its curves), pattern (and its copies) or
    // constraint, plus every constraint that refers to something removed. A text's curve or anchor
    // takes the text with it; a text that followed a removed curve stays where it was, straight. A
    // pattern's copy takes its instance (it is skipped from then on), a seed its copies, the last
    // seed the pattern; a pattern whose line goes keeps its direction, and one whose centre goes gets
    // a point of its own there. Returns false if the id is unknown or the origin.
    bool remove(Id id);

    Point* point(Id id);
    const Point* point(Id id) const;
    Curve* curve(Id id);
    const Curve* curve(Id id) const;
    Constraint* constraint(Id id);
    const Constraint* constraint(Id id) const;
    Text* text(Id id);
    const Text* text(Id id) const;
    Pattern* pattern(Id id);
    const Pattern* pattern(Id id) const;

    // Each list is kept in id order, which lookups rely on: change the items in place, but add and
    // remove them only through the functions above.
    const std::vector<Point>& points() const { return m_points; }
    const std::vector<Curve>& curves() const { return m_curves; }
    const std::vector<Constraint>& constraints() const { return m_constraints; }
    const std::vector<Text>& texts() const { return m_texts; }
    const std::vector<Pattern>& patterns() const { return m_patterns; }
    std::vector<Point>& points() { return m_points; }
    std::vector<Curve>& curves() { return m_curves; }
    std::vector<Constraint>& constraints() { return m_constraints; }
    std::vector<Text>& texts() { return m_texts; }
    std::vector<Pattern>& patterns() { return m_patterns; }

    double arcRadius(const Curve& arc) const;
    // Current value of a dimension measured from the geometry (what a driven dimension shows).
    std::optional<double> measure(const Constraint& c) const;
    // Gives a curve whose type changed (a trimmed circle became an arc) the next number of its new
    // kind, so its name stays unique.
    void renumber(Id curve);
    // Stable display names numbered per kind in creation order: "Line3", "Point5", "D2"
    // (dimensions), "Coincident4". Deleting an entity does not renumber the others.
    std::string name(Id id) const;

    // The id the next thing drawn gets. Undo gives a sketch back as it was, and what is drawn then must not get
    // the id of something undone, which a script may still hold: the ids go on from the highest one given.
    Id nextId() const { return m_next; }
    void goOnFrom(Id next) { m_next = std::max(m_next, next); }

    // The same things in it; the id the next one gets does not count.
    bool operator==(const Sketch& o) const {
        return m_origin == o.m_origin && m_counters == o.m_counters && m_points == o.m_points && m_curves == o.m_curves &&
               m_constraints == o.m_constraints && m_texts == o.m_texts && m_patterns == o.m_patterns;
    }

    // Everything, ids and numbering included (the .blpart file). fromJson leaves `out` untouched
    // and fills `error` when the data does not fit.
    nlohmann::json toJson() const;
    static bool fromJson(const nlohmann::json& j, Sketch& out, std::string* error = nullptr);
    // Why fromJson would refuse this sketch once written; empty when it would not.
    std::string problem() const;

private:
    int nextNumber(int kind) { return ++m_counters[kind]; }

    Id m_origin = 0;
    Id m_next = 1;
    std::map<int, int> m_counters; // kind -> last number handed out
    std::vector<Point> m_points;
    std::vector<Curve> m_curves;
    std::vector<Constraint> m_constraints;
    std::vector<Text> m_texts;
    std::vector<Pattern> m_patterns;

    void makeTextCurves(Text& t);
    Id copyItem(Id seed, const Pattern& p, int i, int j); // a copy of a seed, put in place
};

} // namespace bl::sketch
