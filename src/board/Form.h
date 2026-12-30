#pragma once

// The form of a board: its edge, cut-outs and holes, and what is kept free on it. All of that is drawn in ordinary sketches,
// kept as a part keeps its own (doc/PartModel.h) with dimensions, relations, equations and links to other parts. They are the
// only home of these lines. What the layout, the rule check and the 3D board need, in whole nanometres, is worked out from
// them after each change and never saved.
//
// Of the outline sketch, whose X and Y are those of the board seen from above:
//   the closed line round everything else is the edge of the board;
//   circles and slots inside it are holes, all other closed lines are cut-outs;
//   construction lines only help to draw.
// A sketch of a keep-out has the name and the id of its KeepOut, which says what is forbidden there.

#include "board/Layout.h"

#include <QMap>
#include <QSet>

#include <memory>
#include <optional>
#include <vector>

namespace bl::doc {
struct BoardShape;
struct PartModel;
struct SketchFeature;
} // namespace bl::doc
namespace bl::sketch {
class Sketch;
}

namespace bl::board {

struct Design;

// Where two ends count as joined: a micrometre, far below what can be made, and above what a file with four decimals loses.
inline constexpr Length kJoined = 1'000;

struct HoleNote { // what a sketch does not say
    QString name;
    bool plated = false;

    bool operator==(const HoleNote&) const = default;
};

struct FormShape;
struct Fault;

struct Form {
    std::shared_ptr<const doc::PartModel> sketches; // shared between the steps of the undo history, never changed; null: none yet
    QUuid outline;                                  // which of them it is; null: the board has none yet
    QMap<int, HoleNote> holes;                      // by the circle, or of a slot the curve with the lowest number

    // What follows from these: followForm() works it out, and it is never saved.
    std::shared_ptr<const FormShape> shape;       // of the outline; the same one while that is the same. Null: there is none
    QMap<QUuid, QList<Fault>> keepOutFaults;      // of the keep-outs whose sketch has any
    std::shared_ptr<const doc::PartModel> worked; // the sketches all that is from

    const doc::SketchFeature* sketch(const QUuid& id) const; // null: there is none
    bool isEmpty() const { return !sketches && outline.isNull() && holes.isEmpty(); }
};
bool operator==(const Form& a, const Form& b); // without what follows

// --- what follows ------------------------------------------------------------------------------------------

struct FormLine { // straight, or an arc from one end to the other
    int curve = 0; // of the sketch
    Point from, to; // the same for a whole circle
    std::optional<Point> centre;
    bool clockwise = false;

    bool operator==(const FormLine&) const = default;
};
struct FormLoop { // counter-clockwise, from the curve with the lowest number
    enum class Kind { Edge, CutOut, Hole };
    Kind kind = Kind::CutOut;
    std::vector<FormLine> lines;
    planar::Ring ring; // the same with arcs as short straight lines, see arcPoints()
};
struct BoardHole { // through the whole board; a slot is where a round tool goes from one end to the other
    QUuid id;       // the same as long as its curve is there
    int curve = 0;
    QString name;
    Point from, to; // the same for a round one
    Length size = 0;
    bool plated = false;

    bool isSlot() const { return from != to; }
    bool operator==(const BoardHole&) const = default;
};
struct Fault { // something drawn that cannot be made like that
    enum class Kind {
        Empty,     // nothing is drawn
        Gap,       // the line does not close: between `at` and `to`
        Branch,    // `count` lines meet
        Crossing,  // a line crosses or touches itself
        OverEdge,  // the hole or cut-out `one` reaches over the edge
        Together,  // the holes or cut-outs `one` and `other` run into each other
        Inside,    // `one` lies in `other`, where there is no board any more
        Outside,   // `one` lies outside the edge
        Text,      // a text, which is not cut
        TooFar,    // more than kBoardLimit away
    };
    Kind kind = Kind::Empty;
    QUuid sketch;
    Point at, to;
    int one = 0, other = 0; // curves of the sketch
    int count = 0;

    bool operator==(const Fault&) const = default;
};
struct FormShape {
    planar::Area board;          // within the edge, without the cut-outs; the holes are not taken out. Empty: the edge does not close
    std::vector<FormLoop> loops; // the edge first, if there is one
    std::vector<FormLine> loose; // what does not close
    QList<BoardHole> holes;
    QList<Fault> faults;
    QUuid sketch; // what it is of, and with which notes
    QMap<int, HoleNote> notes;

    const BoardHole* hole(const QUuid& id) const;
};
QString textOf(const Fault& fault, const Design& design); // in words, with places as the board's window tells them
QList<Fault> faultsOf(const Form& form);                  // of the outline, and then of the keep-outs
QList<Finding> formFindings(const Design& design);        // the same in words, with the sketch as the item

// Brings together what belongs together, and works out the rest. What it finds without a sketch gets one: a keep-out that only
// has points, and lines on the outline layer of the layout, which become part of the outline. With `before` it also knows what
// was changed: the sketch of a keep-out that was removed goes, and one that was renamed or drawn anew takes that over.
void followForm(Design& design, const Design* before = nullptr);

// An arc as points, both ends included, with every straight line between them within half a micrometre of the arc. It goes
// counter-clockwise from `from`; from == to is a whole turn. Only sums, products, quotients and square roots are used, whose
// results every processor rounds alike, so the points are the same on every computer.
std::vector<Point> arcPoints(Point centre, Point from, Point to);
// Millimetres of a sketch in nanometres. The last digits of a solved sketch are noise: a place that is meant to be halfway
// between two nanometres always goes up, whatever that noise is.
Length sketchLength(double mm);
Point sketchPoint(double x, double y);

// What the lines of a sketch are for a board: all of FormShape but the names of its holes, which are only those in `notes`.
FormShape shapeOf(const sketch::Sketch& sketch, const QMap<int, HoleNote>& notes = {});

// The closed lines of a sketch for a keep-out, the largest first: what lies in one of them, but not in one inside it. None when
// anything in it does not close or crosses.
std::vector<FormLoop> closedLoops(const sketch::Sketch& sketch, QList<Fault>* faults = nullptr);
// The same as one line. Several are joined by a line that is walked there and back, which has no area: planar::Area::clean()
// leaves nothing of it.
QList<Point> oneOutline(const std::vector<FormLoop>& loops);

// --- changing it --------------------------------------------------------------------------------------------

// These go with FormDocument::edit(), which works the sketches out as a part does. FormEdit.h has them as steps to undo.

// Takes a sketch in as the outline, in place of the one there is. Names and plating of the holes stay where a hole of the new
// one is at the same place; `notes` go before them.
void setOutline(doc::PartModel& sketches, Form& form, sketch::Sketch outline, const QMap<int, HoleNote>& notes = {});
// Adds a sketch with a name of its own, near `name` when that is taken.
QUuid addSketch(doc::PartModel& sketches, const QString& name, sketch::Sketch sketch);
void removeSketch(doc::PartModel& sketches, const QUuid& id);

struct HoleChange { // what is given is changed
    std::optional<QString> name;
    std::optional<bool> plated;
    std::optional<Length> size;
};
// Empty, or why it cannot be. A new size goes into the hole's dimension when it has one, so that whatever follows from it does.
QString changeHole(doc::PartModel& sketches, Form& form, const BoardHole& hole, const HoleChange& change);

// --- quick starts -------------------------------------------------------------------------------------------

struct RectangleForm {
    Length width = 80 * planar::kPerMm, height = 50 * planar::kPerMm, radius = 3 * planar::kPerMm;
    Length hole = 3'200'000, inset = 4 * planar::kPerMm; // of the four holes, from the edges to their middles; no holes: 0
};
QString problemWith(const RectangleForm& form);       // empty: it can be made
sketch::Sketch rectangleOf(const RectangleForm& form); // its lower left corner at (0, 0), all of it dimensioned

struct FormStart { // a sketch that came from somewhere, and what there is to say about it
    std::shared_ptr<::bl::sketch::Sketch> sketch;
    QMap<int, HoleNote> holes;
    struct Area { // a keep-out that came along
        KeepOut keepOut; // its outline is in the sketch
        std::shared_ptr<::bl::sketch::Sketch> sketch;
    };
    QList<Area> areas;
    QStringList notes;
    QString error; // not empty: there is nothing
};
FormStart formFromFile(const QString& path); // a DXF file by its ending, or else a board file
FormStart formFromDxf(const QByteArray& dxf);
FormStart formFromShape(const doc::BoardShape& board); // of a board file, or of a Board feature
FormStart formFromSketch(sketch::Sketch sketch);       // of a face, or drawn in a part; moved to (0, 0) when it is too far out

// --- in three dimensions ------------------------------------------------------------------------------------

// The board as the 3D board is made from it: outline, cut-outs, holes, thickness, and the keep-outs with their sides and
// heights. Without an edge that closes the outline is empty.
doc::BoardShape boardShapeOf(const Design& design);

// --- what is outside ---------------------------------------------------------------------------------------

// The parts, tracks, vias and drawings on copper that are not wholly on the board: over its edge or in a cut-out. Of a part
// only the pads count, as connectors reach over the edge on purpose. Nothing while the edge does not close.
class Outside {
public:
    Outside();
    ~Outside();
    Outside(Outside&&) noexcept;
    Outside& operator=(Outside&&) noexcept;

    const QSet<QUuid>& follow(const Design& now); // looks again only at what differs from the last time

private:
    struct State;
    std::unique_ptr<State> m;
};
QList<Finding> outsideFindings(const Design& design, const QSet<QUuid>& outside); // "R1 is not wholly on the board."

// --- files --------------------------------------------------------------------------------------------------

nlohmann::json toJson(const Form& form);
Form formFrom(const nlohmann::json& j); // throws std::runtime_error with the reason

} // namespace bl::board
