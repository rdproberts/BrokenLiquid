#pragma once

// What a part has that a drawing must dimension (see AutoDimension.h): the places along its axes, its
// round faces, slopes, and the notes that can stand for many of them; and which of it the annotations
// of a sheet already say. Used by Auto Dimension and Auto Drawing.

#include "drawing/Annotations.h"
#include "drawing/DrawingModel.h"

#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bl::drawing {

// A view square to the model's axes.
struct SquareView {
    const View* view = nullptr;
    int axis[3] = {0, 1, 2};       // the model axes along the sheet's X, its Y and towards the viewer
    double sign[3] = {1.0, 1.0, 1.0};
};
std::optional<SquareView> squareView(const View& view);

// Whether two axes are on one line, whichever way each points.
inline bool sameLine(const gp_Ax1& a, const gp_Ax1& b, double angular, double linear) {
    return a.IsCoaxial(b, angular, linear) || a.IsCoaxial(b.Reversed(), angular, linear);
}

// One cylinder of the part (its faces may be several).
struct Round {
    gp_Ax1 axis;
    int k = -1; // the model axis it runs along; -1: at an angle
    std::array<double, 3> at = {}; // its axis' place across k
    double radius = 0.0;
    double from = 0.0, to = 0.0; // along k
    double sweep = 0.0;          // how far round it goes
    bool hole = false;           // the material is outside
    bool blend = false;          // a fillet or the like: where it is follows from its neighbours
    int tangents = 0;            // flat neighbours it runs into smoothly, per ...
    std::array<std::optional<double>, 3> beside; // ... axis: their place along it
    int feature = -1;            // index of the Hole feature that made it
    bool threaded = false;       // has a thread cut into it: many small pieces, taken together
    bool swept = false;          // from a sweep or loft: its sketches say what it is
    bool lead = false;           // in a circuit board, for the leads of a part: where that stands says where it is
    std::string original, copy;  // its face's name, and which copy of it this is when it was patterned
    std::vector<TopoDS_Face> faces;

    bool full() const;
};

// A flat face at an angle to one model axis, or a cone.
struct Slope {
    bool cone = false;
    int m = 2;                          // the axis a flat one runs along; a cone's axis
    std::array<std::array<double, 3>, 2> ends = {}; // two points across it, as model coordinates
    double along = 0.0, angle = 0.0;    // as a chamfer: how far along the axis, and its angle to it
    bool drafted = false;               // a draft note says its angle
    bool corner = true;                 // takes the corner off two faces nearly square to each other
    TopoDS_Face face;
};

// Something a note with a field can say for the whole part.
struct NoteNeed {
    QString field; // "Fillet1.Radius"
    enum class Kind { Fillet, Wall, Draft } kind = Kind::Fillet;
    double value = 0.0; // mm or radians
    int faces = 0;
};

// Places along one axis, joined where something says how far they are apart.
class Places {
public:
    int add(double at, double tolerance);          // the place there, made if there is none
    int find(double at, double tolerance) const;   // -1: none there
    bool join(int a, int b);                       // false if they already were
    bool joined(int a, int b) const;
    int size() const { return static_cast<int>(m_at.size()); }
    double at(int i) const { return m_at[i]; }
    int root(int i) const;
    // Numbers stay as they are; in ascending order of place.
    std::vector<int> sorted() const;

    std::vector<bool> flat; // per place: a flat face is there
    std::vector<bool> round; // per place: a round face's axis is there
    std::vector<bool> sketched; // per place: a point of a swept or lofted sketch is there
    std::vector<bool> beside;   // per place: a flat face whose place follows from the round one it runs into

private:
    std::vector<double> m_at;
    std::vector<int> m_parent;
};

// A point of a sketch that a sweep or loft was made from, where the sketch does not say everything itself.
struct SketchedPoint {
    QUuid sketch;
    sketch::Id point = 0;
    std::array<double, 3> at = {};
};

struct PartStudy {
    const doc::PartModel* part = nullptr;
    double size = 1.0, tolerance = 1e-5;
    std::array<double, 3> low = {}, high = {}; // the part's box
    std::array<Places, 3> places;
    std::vector<Round> rounds;
    std::vector<Slope> slopes;
    std::vector<NoteNeed> notes;
    std::vector<SketchedPoint> sketched;
    bool freeForm = false; // has faces nothing here can dimension

    static PartStudy of(const doc::PartModel& part);
    // The round face a circle seen along `k` at (x, y, z; across k) with the radius is an edge of; -1: none.
    int roundAt(int k, const std::array<double, 3>& at, double radius) const;
};

// Round faces that one diameter, radius or callout speaks for.
struct RoundGroup {
    std::vector<int> rounds; // indices into PartStudy::rounds
    double radius = 0.0;
    int k = -1;
    bool hole = false, full = false, blend = false;
    int feature = -1;
    int count = 0; // how many the reader is to find
};
std::vector<RoundGroup> groupsOf(const PartStudy& study);
// Three or more equal holes evenly round an axis something else is on too.
struct BoltCircle {
    int group = -1;
    int center = -1; // a round face on the middle
    double radius = 0.0;
};
std::vector<BoltCircle> boltCirclesOf(const PartStudy& study, const std::vector<RoundGroup>& groups);

// The fields ("Fillet1.Radius") the sheet's notes show.
QStringList fieldsOn(const Sheet& sheet);

} // namespace bl::drawing
