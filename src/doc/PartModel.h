#pragma once

#include "core/Units.h"
#include "doc/BoardPrint.h"
#include "doc/ElectricalData.h"
#include "doc/Rendering.h"
#include "doc/Section.h"
#include "doc/PointCloud.h"
#include "doc/ThreadTables.h"
#include "kernel/Curves.h"
#include "kernel/Import.h"
#include "kernel/Joints.h"
#include "kernel/Naming.h"
#include "kernel/Plastic.h"
#include "kernel/Weld.h"
#include "kernel/Primitives.h"
#include "kernel/FaceEdit.h"
#include "kernel/SheetMetal.h"
#include "kernel/SplitScale.h"
#include "kernel/RibDome.h"
#include "sketch/Sketch.h"
#include "sketch/Solver.h"

#include <TopoDS_Shape.hxx>
#include <gp_Ax3.hxx>
#include <gp_Trsf.hxx>

#include <QColor>
#include <QMap>
#include <QString>
#include <QUuid>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace bl::doc {

struct BoardShape;
struct BoardFit;
struct RouteGraph;
struct RouteDefaults;
struct BuiltRoute;

// One solid body of a part, as the last rebuild left it (PLAN.md 6.4). Bodies are made by
// features; their name, visibility and colour are the user's and survive rebuilds. Copying a Body
// is cheap: shapes are reference counted.
struct Body {
    QUuid id = QUuid::createUuid();
    QString name;
    TopoDS_Shape shape;
    kernel::NamedShape named;      // `shape` with persistent face names (ADR 0003)
    bool isSurface() const { return kernel::isSurface(shape); }
    QUuid feature;                 // the feature that created the body
    QString sourceFile;            // where it was imported from
    bool visible = true;
    std::optional<QColor> color;   // user override; unset = the part's colour, else the default
    std::vector<std::pair<kernel::FaceRef, QColor>> faceColors; // single faces in their own colour, found by name
    std::shared_ptr<const kernel::Stock> stock;
};

// A custom property of a part (PLAN.md 3.2): part number, description, ... for title blocks and
// bills of materials.
struct CustomProperty {
    QString name;
    QString value;

    bool operator==(const CustomProperty&) const = default;
};

// A 2D sketch on a plane (PLAN.md 6.6). The plane's X and Y directions are the sketch's axes and
// its location is the sketch origin. A sketch on a model face keeps a reference to the face and
// follows it when the model changes.
struct SketchFeature {
    QUuid id = QUuid::createUuid();
    QString name;            // "Sketch1"
    QString planeName;       // "Front Plane", "Face of Body1"
    gp_Ax3 plane;
    std::optional<kernel::FaceRef> face; // set when sketched on a model face
    QUuid onPlane;                       // set when sketched on a reference plane (a Plane feature)
    ::bl::sketch::Sketch sketch;
    ::bl::sketch::SketchStatus status = ::bl::sketch::SketchStatus::UnderDefined; // as last solved
    bool visible = true;

    bool same(const SketchFeature& o) const {
        return id == o.id && name == o.name && visible == o.visible && planeName == o.planeName && status == o.status &&
               sketch == o.sketch && face == o.face && onPlane == o.onPlane &&
               plane.Location().IsEqual(o.plane.Location(), 0.0) && plane.Direction().IsEqual(o.plane.Direction(), 0.0) &&
               plane.XDirection().IsEqual(o.plane.XDirection(), 0.0);
    }
};

enum class FeatureType {
    Import,
    Sketch,
    Extrude,
    Revolve,
    Fillet,
    Chamfer,
    Shell,
    FaceEdit,
    Draft,
    Plane,
    Mirror,
    Pattern,
    Hole,
    Sweep,
    Loft,
    Axis,
    Point,
    Combine,
    Move,
    SplitBody,
    SplitFace,
    Scale,
    Csys,
    Primitive,
    SheetMetal,
    Plastic,
    Weld,
    Rib,
    Dome,
    Curve,
    Thread,
    Emboss,
    Joint,
    Dogbone,
    Surface,
    Connection,
    Board,
    Openings,
    Route,
    Fitting,
    Unknown, // a feature this version cannot build (UnknownParams)
};

enum class FeatureState {
    Ok,
    Warning,    // built, but something needs a look (a reference had to be repaired)
    Error,      // not built: `message` says why; later features build without it
    Suppressed, // switched off by the user
    RolledBack, // below the rollback bar
};

// A plane features and sketches can work from: one of the three default planes, a reference plane
// (Plane feature), or a flat model face (a persistent reference, ADR 0003).
struct PlaneRef {
    int standard = 0;                    // 0 Front, 1 Top, 2 Right: used when `feature` and `face` are unset
    QUuid feature;                       // a reference plane
    std::optional<kernel::FaceRef> face; // a flat face

    bool operator==(const PlaneRef&) const = default;
};

// A direction or an axis: one of the default axes, a model edge (a straight edge's line, a round
// edge's centre axis) or a model face (a flat face's normal, a cylinder's or cone's axis).
struct AxisRef {
    int standard = 0;                    // 0 X, 1 Y, 2 Z: used when `feature`, `edge` and `face` are unset
    QUuid feature;                       // a reference axis
    std::optional<kernel::EdgeRef> edge;
    std::optional<kernel::FaceRef> face;

    bool operator==(const AxisRef&) const = default;
};

inline AxisRef standardAxis(int standard) { // 0 X, 1 Y, 2 Z
    AxisRef axis;
    axis.standard = standard;
    return axis;
}

// A point features can use: a reference point, a point of a model edge or the centre of a face,
// found again by name on every rebuild. With none of them set, the origin.
enum class PointAt { Start, End, Middle, Centre }; // of `edge`: its ends, its middle, a round edge's centre

struct PointRef {
    QUuid feature;                       // a reference point
    std::optional<kernel::EdgeRef> edge; // with `at`
    PointAt at = PointAt::Middle;
    std::array<double, 3> hint = {};     // Start/End: where the end was when picked (an edge can turn round)
    std::optional<kernel::FaceRef> face; // its centre of area

    bool isSet() const { return !feature.isNull() || edge || face; }
    bool operator==(const PointRef&) const = default;
};

// How far an extrude goes: a depth (Blind; Mid Plane: half each way), through every body, up to
// a point (its distance from the sketch plane), or up to a surface (where the extrusion first
// meets it; a face is extended to meet the whole profile).
enum class EndCondition { Blind, ThroughAll, MidPlane, UpToVertex, UpToSurface };

struct RibParams : kernel::RibSizes {
    QUuid sketch;
    bool operator==(const RibParams&) const = default;
};

// Curves in space (PLAN.md 12.1), paths for sweeps and pipes: a helix or spiral starting on the one
// circle of a sketch, a sketch projected onto faces along its normal, or where faces meet a plane
// or other faces.
enum class CurveKind { Helix, Spiral, Projected, Intersection };
// What sets a helix's size: the other one of height, pitch and turns follows.
enum class HelixBy { PitchAndTurns, HeightAndTurns, HeightAndPitch };
struct CurveParams : kernel::HelixSizes { // radius and start: from the sketch's circle and the angle
    CurveKind kind = CurveKind::Helix;
    QUuid sketch;                         // Helix, Spiral, Projected
    HelixBy by = HelixBy::PitchAndTurns;
    double height = 20.0;                 // Helix: with HeightAnd...
    bool reverse = false;                 // Helix: down from the sketch instead of up
    std::vector<kernel::FaceRef> faces;   // Projected: onto these; Intersection: these ...
    std::optional<PlaneRef> plane;        // ... with this plane
    std::vector<kernel::FaceRef> others;  // ... or, with no plane, these

    // The pitch and turns a helix has, worked out from what sets it.
    kernel::HelixSizes sizes() const {
        kernel::HelixSizes s = *this;
        if (by == HelixBy::HeightAndTurns) {
            s.pitch = turns > 0.0 ? height / turns : 0.0;
        } else if (by == HelixBy::HeightAndPitch) {
            s.turns = pitch > 0.0 ? height / pitch : 0.0;
        }
        return s;
    }
    bool operator==(const CurveParams&) const = default;
};

struct DomeParams {
    std::vector<kernel::FaceRef> faces;
    double height = 3.0;
    bool continuous = false;
    bool operator==(const DomeParams&) const = default;
};

// A modelled thread (PLAN.md 12.1), cut into a cylindrical face: on a shaft it is external, in a
// hole internal. It starts at one end of the face and runs along it.
struct ThreadParams {
    std::optional<kernel::FaceRef> face;
    bool flip = false;                              // start from the face's other end
    ThreadFamily family = ThreadFamily::MetricCoarse;
    QString size = QStringLiteral("M6x1");          // in the family's table; empty: custom
    double major = 6.0, pitch = 1.0;                // mm: the size's, or custom ones
    bool fullLength = true;                         // the whole face ...
    double length = 10.0;                           // ... or this far from its start
    double offset = 0.0;                            // mm from the end of the face to where it starts
    double clearance = 0.0;                         // mm of play for 3D printing
    bool leftHand = false;

    bool operator==(const ThreadParams&) const = default;
};

// Emboss and engrave (PLAN.md 12.1): a sketch's closed shapes and text laid on a flat face, or
// wrapped round a cylindrical one, and raised from it or cut into it.
struct EmbossParams {
    QUuid sketch;
    std::optional<kernel::FaceRef> face;
    bool engrave = false; // cut into the face instead of raised from it
    double height = 1.0;  // mm: raised this high, or cut this deep

    bool operator==(const EmbossParams&) const = default;
};

// Plate joint (PLAN.md 12.1): two plates that run into each other cut into fingers where they
// overlap (kernel::JointSizes): a finger joint at a corner; tabs and slots where one plate's edge runs
// into the other's face.
constexpr int kMaxJointFingers = 500;
struct JointParams : kernel::JointSizes {
    QUuid first, second; // the two plate bodies

    bool operator==(const JointParams&) const = default;
};

// Dogbones (PLAN.md 12.1): reliefs in the inside corners a round tool leaves rounded, at every
// corner of a picked face's body that runs square to the face (the side the tool comes from).
struct DogboneParams {
    std::vector<kernel::FaceRef> faces;
    double toolDiameter = 6.0; // mm

    bool operator==(const DogboneParams&) const = default;
};

using kernel::SheetKind;
inline constexpr std::array sheetNames{"BaseFlange", "EdgeFlange", "MitreFlange", "Tab",
                                       "SketchedBend", "Hem", "Jog", "SheetCorner",
                                       "FlatPattern", "Unfold", "Fold", "ConvertSheet"};
inline constexpr std::array sheetKeys{"base-flange", "edge-flange", "mitre-flange", "tab",
                                      "sketched-bend", "hem", "jog", "sheet-corner",
                                      "flat-pattern", "unfold", "fold", "convert-sheet"};

struct SheetParams : kernel::SheetOptions {
    kernel::SheetRules rules; // set on the base flange
    QUuid sketch;
    std::vector<kernel::EdgeRef> edges;
    bool centred = false;
    kernel::FaceRef fixed;
    std::vector<kernel::FaceRef> bends; // inner faces to unfold, empty for all
    double grain = 0;

    bool operator==(const SheetParams&) const = default;
};

enum class WeldKind { Member, Trim, Cap, Gusset };
inline constexpr std::array weldKeys{"structural-member", "trim-extend", "end-cap", "gusset"};
inline constexpr std::array weldNames{"Member", "TrimExtend", "EndCap", "Gusset"};

struct WeldParams {
    WeldKind kind = WeldKind::Member;
    std::vector<QUuid> paths;
    kernel::StockSection section;
    kernel::JointStyle joint = kernel::JointStyle::Mitre;
    double angle = 0, x = 0, y = 0, gap = 0;
    QUuid member, other;
    std::optional<kernel::FaceRef> face;
    bool start = false;
    double thickness = 3, inset = 0, chamfer = 0, size = 30, position = 0;

    bool operator==(const WeldParams&) const = default;
};

using kernel::PlasticKind;
inline constexpr std::array plasticNames{"LipGroove", "SnapHook", "SnapGroove", "MountingBoss"};
inline constexpr std::array plasticKeys{"lip-groove", "snap-hook", "snap-groove", "mounting-boss"};

struct PlasticParams : kernel::PlasticSizes {
    kernel::FaceRef face;
    std::vector<kernel::EdgeRef> edges;
    QUuid target, hook, sketch;
    std::vector<std::array<double, 2>> positions; // mm in the face's sketch axes
    QString size = QStringLiteral("M3");

    bool operator==(const PlasticParams&) const = default;
};

using kernel::PrimitiveKind;
inline constexpr std::array primitiveNames{"Box", "Cylinder", "Sphere", "Cone", "Torus", "Spring", "Pipe"};

// Primitives (PLAN.md 12.1). X and Y are measured on the plane before turning the solid.
// A pipe can follow its path in place or start at the given point.
struct PrimitiveParams : kernel::PrimitiveSizes {
    PlaneRef plane;
    double x = 0.0, y = 0.0, angle = 0.0;
    bool reverse = false;
    bool cut = false, merge = true;
    QUuid path;
    std::vector<kernel::EdgeRef> edges;
    bool followPath = true;

    bool operator==(const PrimitiveParams&) const = default;
};

enum class ThinSide { Both, First, Second };

struct ThinParams {
    bool enabled = false;
    double thickness = 1.0; // total wall thickness, including when centred
    ThinSide side = ThinSide::Both;
    bool capEnds = false;

    bool operator==(const ThinParams&) const = default;
};

// Extrude and Extrude Cut (PLAN.md 6.7).
struct ExtrudeParams {
    QUuid sketch;
    bool cut = false;
    EndCondition end = EndCondition::Blind;
    double depth = 10.0;    // mm; Mid Plane: total depth
    bool reverse = false;   // extrude against the sketch normal
    bool direction2 = false; // also extrude the other way, `depth2` (blind)
    double depth2 = 10.0;
    bool merge = true;      // boss: merge with the bodies it touches (false: always a new body)
    PointRef upToPoint;                      // Up To Vertex: a corner, a point of an edge or a reference point
    PlaneRef upToPlane;                      // Up To Surface: a default or reference plane, unless ...
    std::optional<kernel::FaceRef> upToFace; // ... a model face (flat or curved) is set
    TopoDS_Face limitSurface; // last surface picked in another component, in part coordinates
    double draft = 0.0; // degrees the sides lean in going away from the sketch plane (out when negative)
    bool flipSide = false; // cut: remove what is outside the contours (between the same ends) instead

    ThinParams thin;
    bool operator==(const ExtrudeParams&) const = default;
};

// Revolve and Revolve Cut (PLAN.md 6.7): the sketch's closed regions turned about a
// line of the same sketch (normally a centerline).
struct RevolveParams {
    QUuid sketch;
    bool cut = false;
    ::bl::sketch::Id axis = 0; // a line of the sketch; 0: its first centerline
    std::optional<AxisRef> axisRef; // instead of a sketch line: a model edge or face, a reference or default axis
    double angle = 360.0;  // degrees, (0, 360]
    bool reverse = false;  // turn the other way round the axis
    bool midPlane = false; // half the angle each way from the sketch plane
    bool direction2 = false; // also `angle2` degrees the other way from the sketch plane (not with midPlane)
    double angle2 = 90.0;
    bool merge = true;

    ThinParams thin;
    bool operator==(const RevolveParams&) const = default;
};

// Fillet (constant radius) and Chamfer on picked model edges (PLAN.md 6.7). The edges are stored as
// persistent references (ADR 0003) and found again on every rebuild.
struct FilletParams {
    std::vector<kernel::EdgeRef> edges;
    std::vector<kernel::FaceRef> faces; // every corner edge of these faces is rounded too ...
    std::vector<QUuid> features;        // ... and of every face these features made
    double radius = 2.0;
    bool variable = false;  // the radius runs evenly from `radius` at the start of each chain of edges ...
    double endRadius = 4.0; // ... to this at its end (PLAN.md 12.1)
    bool setback = false;         // corners where three or more of the edges meet are cut back ...
    double setbackDistance = 6.0; // ... this far from the vertex and closed by one smooth patch (PLAN.md 12.1)
    // A face fillet (PLAN.md 12.1): where a face of the first set meets one of the second, instead of
    // the items above.
    std::vector<kernel::FaceRef> faceSet1, faceSet2;

    bool faceFillet() const { return !faceSet1.empty() || !faceSet2.empty(); }
    bool operator==(const FilletParams&) const = default;
};

enum class ChamferType { Distance, TwoDistances, AngleDistance };

struct ChamferParams {
    std::vector<kernel::EdgeRef> edges;
    std::vector<kernel::FaceRef> faces; // as for FilletParams; the first distance goes on these faces
    std::vector<QUuid> features;
    ChamferType type = ChamferType::Distance;
    double distance = 1.0;
    double distance2 = 1.0; // TwoDistances: on the second face of each edge
    double angle = 45.0;    // AngleDistance: degrees between the bevel and the face `distance` is on
    bool flip = false;      // TwoDistances, AngleDistance: swap the two faces of each edge

    bool operator==(const ChamferParams&) const = default;
};

// Shell (PLAN.md 6.7): hollows a body out into walls of one thickness, with the picked faces left
// open. The faces are persistent references (ADR 0003), found again on every rebuild.
struct ShellParams {
    std::vector<kernel::FaceRef> faces; // faces to remove
    double thickness = 2.0;
    bool outward = false; // walls grow outwards: the body keeps its inside and gets bigger

    bool operator==(const ShellParams&) const = default;
};

// Draft (PLAN.md 6.7): tilts faces by an angle about the lines where they cross the neutral plane
// (a flat face that stays put), so the body narrows going away from it into the material. The
// faces are persistent references (ADR 0003).
struct DraftParams {
    kernel::FaceRef neutral;             // a flat face
    std::vector<kernel::FaceRef> faces;  // faces to tilt
    double angle = 3.0;                  // degrees
    bool reverse = false;                // tilt the other way: the body widens away from the neutral plane

    bool operator==(const DraftParams&) const = default;
};

// Mirror (PLAN.md 6.7): features, faces or bodies mirrored about a plane. A mirrored feature's
// solid is added or cut again on the other side; a face stands for the feature that made it. A
// mirrored body merges into its original when they touch (a symmetric part, mirrored about one of
// its own faces), or becomes a body of its own.
struct MirrorParams {
    PlaneRef plane;
    std::vector<QUuid> features;        // the features to mirror (extrudes, revolves, holes, sweeps, lofts) ...
    std::vector<kernel::FaceRef> faces; // ... and the features that made these faces; with neither ...
    std::vector<QUuid> bodies;          // ... the bodies to mirror (empty: all of them)
    bool merge = true;                  // false: the copies are always new bodies

    bool operator==(const MirrorParams&) const = default;
};

// Reference plane (PLAN.md 6.7), for sketches and features that need a plane where there is no
// face (loft profiles, mirrors):
//   Offset: at a distance from a plane (a default plane, a reference plane or a flat face);
//   Angle: through a line running along a plane, turned from it by an angle;
//   ThreePoints: through three points;
//   ParallelAtPoint: parallel to a plane, through a point;
//   NormalToCurve: square to an edge, at its start, middle or end;
//   MidPlane: midway between two parallel planes.
enum class PlaneKind { Offset, Angle, ThreePoints, ParallelAtPoint, NormalToCurve, MidPlane };

struct PlaneParams {
    PlaneKind kind = PlaneKind::Offset;
    PlaneRef base;          // Offset, Angle, ParallelAtPoint; MidPlane: the first plane
    double distance = 10.0; // Offset: mm along the base plane's normal (0: on it)
    bool flip = false;      // Offset: the other side of the base plane; the others: the normal turned round
    AxisRef axis = standardAxis(0);     // Angle: the line it turns about (running along the base plane)
    double angle = 45.0;           // Angle: degrees, right-handed about the line
    PointRef point1, point2, point3; // ThreePoints; ParallelAtPoint: point1; NormalToCurve: point1, an edge's
                                     // start, middle or end
    PlaneRef plane2 = PlaneRef{0, {}, std::nullopt}; // MidPlane: the second plane

    bool operator==(const PlaneParams&) const = default;
};

// Reference Axis (PLAN.md 6.7): a line for patterns and later features, from a picked edge or
// face (a straight or round edge, a cylinder's or cone's axis, a flat face's normal), where two
// planes cross, or through two points.
enum class AxisKind { Reference, TwoPlanes, TwoPoints };

struct AxisParams {
    AxisKind kind = AxisKind::Reference;
    AxisRef ref;
    PlaneRef plane1, plane2 = PlaneRef{1, {}, std::nullopt}; // TwoPlanes: Front and Top cross on X
    PointRef point1, point2;

    bool operator==(const AxisParams&) const = default;
};

// Combine (PLAN.md 6.7): one body joined with other bodies, cut by them, or cut down to what it
// shares with them. The main body keeps its id (and name and colour); the others are used up,
// unless kept when subtracting or intersecting.
enum class CombineOp { Add, Subtract, Common };

struct CombineParams {
    CombineOp op = CombineOp::Add;
    QUuid target;             // the main body
    std::vector<QUuid> tools; // the bodies combined with it
    bool keepTools = false;   // Subtract, Common: leave the other bodies as they were

    bool operator==(const CombineParams&) const = default;
};

// Move/Copy Body (PLAN.md 6.7): bodies turned about an axis, then moved along X, Y and Z; or copies
// of them put there, the originals staying.
struct MoveParams {
    std::vector<QUuid> bodies;
    double dx = 0.0, dy = 0.0, dz = 0.0; // mm
    AxisRef axis = standardAxis(2);           // rotation axis (default Z)
    double angle = 0.0;                  // degrees about `axis`
    bool copy = false;

    bool operator==(const MoveParams&) const = default;
};

// Coordinate System (PLAN.md 6.7): an origin and X and Z directions. Z is taken as it is and X is
// squared up to it; Y completes a right-handed system. Mass properties and exports can be given in
// it.
struct CsysParams {
    PointRef origin;            // unset: the model origin
    AxisRef xAxis = standardAxis(0); // the X direction (default: the model's X axis)
    AxisRef zAxis = standardAxis(2); // the Z direction (default: the model's Z axis)
    bool flipX = false, flipZ = false;

    bool operator==(const CsysParams&) const = default;
};

// A feature this version does not know: made by an add-on that is not installed, or by a newer
// version of BrokenLiquid (ADR 0009). It cannot be built or edited, but the part opens, the
// feature stays in the history where it was, and saving writes its data back unchanged.
struct UnknownParams {
    std::string type; // the feature type the file names
    QString addon;    // the add-on that made it, when the file says so
    std::string data; // the feature's JSON as read

    bool operator==(const UnknownParams&) const = default;
};

// Reference Point (PLAN.md 6.7): a point picked on the model (a corner, the middle or centre of
// an edge, the centre of a face) or typed coordinates.
enum class PointKind { Reference, Coordinates };

struct PointParams {
    PointKind kind = PointKind::Coordinates;
    PointRef ref;
    double x = 0.0, y = 0.0, z = 0.0; // Coordinates, mm

    bool operator==(const PointParams&) const = default;
};

// Connection Point (docs/adr/0019-connection-points.md): where wires go into a connector, at one pin or at rows of
// them, or where they pass through a clip. The functions are in doc/Connection.h.
enum class ConnectionKind { Pins, Clip };

// How pins in several rows are counted, from the first pin:
//   AlongRows  5 6 7 8    Zigzag  2 4 6 8    Around  8 7 6 5
//              1 2 3 4            1 3 5 7            1 2 3 4
enum class PinOrder { AlongRows, Zigzag, Around };

// A direction: what it is taken from, or with nothing set, `along`.
struct Heading {
    std::optional<AxisRef> ref;
    std::array<double, 3> along{0.0, 0.0, 1.0};
    bool flip = false;

    bool operator==(const Heading&) const = default;
};

struct PinData {
    QString number; // its own, where the count does not fit
    QString name, signal;

    bool operator==(const PinData&) const = default;
};

// The measured centre relative to the first pin. A grid can have empty places.
// Where a measured pin sits, from the first one.
struct PinSeat {
    int row = 0, column = 0;
    std::array<double, 3> offset{};
    bool operator==(const PinSeat&) const = default;
};

struct ConnectionParams {
    ConnectionKind kind = ConnectionKind::Pins;
    PointParams at;                      // the first pin; the middle of a clip
    Heading out;                         // the way wires leave
    Heading up{{}, {0.0, 1.0, 0.0}};     // squared up to `out`; rows lie across it
    double straight = 5.0;               // mm that a wire runs straight, in a clip to both sides (our choice: set it)
    int perRow = 1, rows = 1;
    PointParams corner;                  // with more than one pin: the one furthest from the first, in the last row
    PinOrder order = PinOrder::AlongRows;
    int firstNumber = 1;
    std::vector<PinData> pins;           // in the order they are counted; there may be fewer than there are pins
    double largest = 0.0;                // Clip: mm, the thickest bundle it holds (0: not known)

    std::vector<PinSeat> seats; // empty for evenly spaced pins
    bool onEnds = false;       // each pin was put on an end or a hole of the model: one that has none now is missing
    QString beside;             // open document only, source whose points are kept separately

    double allowance = 0; // insertion beyond the pin, independent of the straight exit
    bool operator==(const ConnectionParams&) const = default;
};

// A null sketch means the cutter is a plane or the plane of a face.
struct SplitParams {
    PlaneRef plane;
    QUuid sketch;
    std::vector<QUuid> bodies;
    std::vector<kernel::FaceRef> faces;
    std::vector<int> keep; // one-based piece numbers, empty for all
    kernel::PieceMarks marks; // filled by the rebuild: the pieces keep their numbers

    bool operator==(const SplitParams&) const = default;
};

using kernel::FaceEditKind;
inline constexpr std::array faceEditNames{"PushPull", "OffsetFaces", "MoveFaces", "ReplaceFace", "DeleteFaces"};
inline constexpr std::array faceEditKeys{"push-pull", "offset-faces", "move-faces", "replace-face", "delete-faces"};

struct FaceEditParams {
    FaceEditKind kind = FaceEditKind::Push;
    std::vector<kernel::FaceRef> faces;
    double distance = 1;
    double dx = 0, dy = 0, dz = 0, angle = 0;
    AxisRef axis = standardAxis(2);
    PlaneRef plane; // a replacement plane or face (including a curved face)
    QUuid surface;
    bool heal = true;
    bool tangent = true; // Push: rounds that run smoothly into the face go with it

    bool operator==(const FaceEditParams&) const = default;
};

struct ScaleParams {
    std::vector<QUuid> bodies;
    bool aboutMass = false; // otherwise use the point, which defaults to the origin
    PointParams point;
    bool uniform = true;
    double x = 1.0, y = 1.0, z = 1.0;

    bool operator==(const ScaleParams&) const = default;
};

enum class SurfaceKind {
    Planar, Extruded, Revolved, Swept, Lofted, Offset, Ruled, Boundary, Patch, Knit, Trim, Untrim, Extend, Thicken
};
inline constexpr std::array surfaceNames{"Planar", "Extruded", "Revolved", "Swept", "Lofted", "Offset", "Ruled",
                                         "Boundary", "Patch", "Knit", "Trim", "Untrim", "Extend", "Thicken"};

enum class Ruling { Direction, Normal, Tangent };

// Which ends of two open rails a boundary surface joins, by the directions they were drawn in. Nearest: the pairs with
// the shorter way between them, which can change with their sizes.
enum class RailEnds { Nearest, Same, Opposite };

struct SurfaceParams {
    SurfaceKind kind = SurfaceKind::Planar;
    std::vector<QUuid> sketches; // profile then path, or loft sections in order
    std::vector<QUuid> rails;    // of a loft: as LoftParams::rails
    std::vector<kernel::EdgeRef> edges;
    std::vector<kernel::FaceRef> faces; // offset faces, end face or ruling support
    std::optional<AxisRef> axis;
    sketch::Id line = 0; // axis in the profile sketch
    double length = 10;
    double back = 0;
    double angle = 360;
    bool reverse = false;
    bool keepNormal = false;
    bool ruled = false;
    Ruling ruling = Ruling::Direction;

    std::vector<PointParams> points; // patch constraints, alongside the guide sketches
    std::vector<QUuid> bodies;    // knit inputs, trim target or sheet to thicken
    double tolerance = 0.001;
    bool solid = false;
    PlaneRef plane;
    QUuid cutter;
    std::vector<int> pieces{1};
    kernel::PieceMarks marks; // filled by the rebuild: the pieces keep their numbers
    bool remove = false;
    bool holesOnly = false;
    RailEnds ends = RailEnds::Nearest;
    bool linear = false;
    bool both = false;
    bool cut = false;
    bool merge = false;

    bool operator==(const SurfaceParams&) const = default;
};

enum class PatternType { Linear, Circular, Curve, Fill };
enum class FillLayout { Square, Staggered, Rings };

// Sweep and Sweep Cut (PLAN.md 6.7): a sketch's closed contours swept along the lines and arcs of
// another sketch.
struct SweepParams {
    QUuid profile;
    QUuid path;
    bool keepNormal = false; // the profile keeps facing the way it was drawn instead of turning with the path
    bool cut = false;
    bool merge = true; // boss: merge with the bodies it touches (false: always a new body)

    bool operator==(const SweepParams&) const = default;
};

// Loft and Loft Cut (PLAN.md 6.7): a solid through the closed contour of each of several sketches,
// in order.
struct LoftParams {
    std::vector<QUuid> profiles;
    std::vector<QUuid> rails; // sketches and curves that touch every profile and that the sides follow
    bool ruled = false; // flat sides between neighbouring profiles instead of smooth ones
    bool cut = false;
    bool merge = true;

    bool operator==(const LoftParams&) const = default;
};

enum class HoleType { Simple, Counterbore, Countersink, Tapped };
enum class HoleStandard { Metric, Inch }; // ISO metric or ANSI inch sizes

// Hole (PLAN.md 6.7): drilled holes at the points of a sketch (or, with no points, at the centres
// of its circles), into the material against the sketch's normal unless reversed.
struct HoleParams {
    QUuid sketch;
    HoleType type = HoleType::Simple;
    double diameter = 6.6;          // mm: the bore
    bool throughAll = true;
    double depth = 10.0;            // blind: depth of the full bore from the sketch plane
    double tipAngle = 118.0;        // blind: degrees across the drill point (0: flat bottom)
    double counterboreDiameter = 11.0;
    double counterboreDepth = 6.4;
    double countersinkDiameter = 13.7;
    double countersinkAngle = 90.0; // degrees across the cone
    bool reverse = false;           // drill along the sketch normal instead
    HoleStandard standard = HoleStandard::Metric; // the sizes offered, and the units of the callout
    // Tapped: `diameter` is the tap drill; the thread is cosmetic (drawn, not modelled) and kept
    // for drawing callouts.
    QString thread = QStringLiteral("M6x1"); // the thread's name in the size table (empty: custom)
    double threadDiameter = 6.0;             // mm: major diameter
    double threadPitch = 1.0;                // mm
    bool threadThrough = false;              // threaded the whole bore ...
    double threadDepth = 12.0;               // ... or this deep from the sketch plane

    bool operator==(const HoleParams&) const = default;
};

// Patterns copy features (their extruded or revolved solid,
// added or cut again at each place) or of whole bodies, in rows along one or two directions or
// round an axis, along a curve or within a region. Instance 0 is the original.
struct PatternParams {
    PatternType type = PatternType::Linear;
    std::vector<QUuid> features; // the features to copy (extrudes, revolves, holes) ...
    std::vector<QUuid> bodies;   // ... or, when there are none, the bodies (empty too: all bodies)
    AxisRef direction;           // Linear: direction 1; Circular: the axis
    bool reverse = false;
    double spacing = 10.0;       // Linear: mm from one instance to the next
    double angle = 360.0;        // Circular: degrees the instances spread over (360: all round)
    int count = 3;               // instances along direction 1 or round the axis, the original included
    bool useDirection2 = false;  // Linear: a second row direction
    AxisRef direction2;
    bool reverse2 = false;
    double spacing2 = 10.0;
    int count2 = 2;
    bool merge = true;           // bodies: copies merge into the bodies they touch
    std::vector<int> skip;       // instance numbers to leave out
    QUuid sketch;                // curve path or fill boundary
    std::vector<kernel::EdgeRef> edges; // model edges instead of a path sketch
    bool equal = true;           // distribute over the whole curve
    bool turn = false;           // follow the tangent
    std::optional<kernel::FaceRef> face; // fill boundary instead of a sketch
    FillLayout layout = FillLayout::Square;
    double margin = 0.0;
    bool limitFill = false;      // stop after count instances

    bool operator==(const PatternParams&) const = default;
};

// A body imported from a STEP, IGES, BREP, STL, OBJ or 3MF file (a dumb solid other features can build on).
struct ImportParams {
    TopoDS_Shape shape;
    QString sourceFile;
    QString bodyName;
    kernel::ShapeColors colors; // what the new body starts with; from then on they are the body's

    bool operator==(const ImportParams& o) const {
        return shape.IsSame(o.shape) && sourceFile == o.sourceFile && bodyName == o.bodyName;
    }
};

// The bodies at one point of the history, with persistent names.
struct BuiltBody {
    QUuid id;
    QUuid creator;
    kernel::NamedShape shape;
    QString pieceName = {}; // initial name for a body made by a split
    std::shared_ptr<const kernel::Stock> stock = {};
    int piece = 0; // its number, for a body made by a split
    std::optional<QColor> color = {}; // when it is new
    std::vector<std::pair<kernel::FaceRef, QColor>> faceColors = {}; // likewise, of single faces
    bool isSurface() const { return kernel::isSurface(shape.shape); }
};
// A reference plane as built: its axes (X and Y in the plane, Z its normal).
struct BuiltPlane {
    QUuid id;
    gp_Ax3 axes;
};
struct BuiltAxis {
    QUuid id;
    gp_Ax1 axis;
};
struct BuiltPoint {
    QUuid id;
    gp_Pnt point;
};
struct BuiltCsys {
    QUuid id;
    gp_Ax3 axes;
};
struct BuiltPin {
    QString number, name, signal;
    gp_Pnt at;
    int row = 0, column = 0;
};
struct BuiltConnection {
    QUuid id;
    ConnectionKind kind = ConnectionKind::Pins;
    gp_Ax3 axes; // at the first pin: Z the way wires leave, Y up, X along the rows
    double straight = 0.0, largest = 0.0;
    std::vector<BuiltPin> pins; // none in a clip
    double allowance = 0;
    // Of a connector on a circuit board: the board's feature, which makes one for each, and the reference, "J1".
    QUuid owner;
    QUuid part; // the body of the connector
    QString name;
};
// A thread of a tapped hole or shaft: from `axis`'s location `length` along it.
struct BuiltThread {
    QUuid feature;
    gp_Ax1 axis;
    double diameter = 0.0;
    double length = 0.0;
    bool throughAll = false; // in a through-all hole: as deep as the material (up to `depth`) wherever it is copied
    double depth = 0.0;      // the thread depth asked for (infinite: the whole bore)
    bool cosmetic = true;    // drawn as lines; otherwise it is in the shape, or only known
    bool external = false;   // on a shaft
    double minor = 0.0;      // mm: a modelled thread's smaller diameter
};
struct BuiltCurve {
    QUuid id;
    TopoDS_Shape shape; // a wire, or a compound of wires
};
struct BuiltHook {
    QUuid id, body;
    gp_Ax3 axes;
    kernel::PlasticSizes sizes;
};
struct BuildState {
    std::vector<BuiltBody> bodies;
    std::vector<BuiltPlane> planes;
    std::vector<BuiltAxis> axes;
    std::vector<BuiltPoint> points;
    std::vector<BuiltCsys> csystems;
    std::vector<BuiltConnection> connections;
    std::vector<BuiltThread> threads;
    std::vector<BuiltCurve> curves;
    QUuid sheetBody;
    kernel::SheetRules sheetRules;
    std::shared_ptr<const kernel::FlatPattern> flat;
    std::shared_ptr<const std::vector<kernel::UnfoldStep>> unfolded;
    std::shared_ptr<const kernel::FlatPattern> developed; // a full unfold including intervening cuts
    TopoDS_Shape refolded;
    std::vector<BuiltHook> hooks;
};

// One entry of the part's history (the Feature Tree). Sketch entries keep their data in
// PartModel::sketches under the same id.
// Results of the last rebuild. A base of Feature so that they are never compared when deciding whether
// anything changed: two results always count as equal.
struct FeatureResult {
    FeatureState state = FeatureState::Ok;
    QString message;
    std::shared_ptr<const BuildState> after; // bodies after this feature, reused while unchanged
    std::shared_ptr<const BuiltRoute> routed;
    bool ofWhole = false; // the warning was found on the finished part, not on what this feature made
    double buildTime = 0.0; // ms it took

    bool operator==(const FeatureResult&) const { return true; }
};

// A self-contained electrical standard part. The same dimensions place the pins and make the body.
struct Fitting {
    QString kind, source;
    int rows = 1, count = 1;
    bool angled = false;
    QMap<QString, double> sizes;

    bool operator==(const Fitting&) const = default;
};

struct Feature : FeatureResult {
    QUuid id = QUuid::createUuid();
    FeatureType type = FeatureType::Extrude;
    QString name; // sketches: their name lives in the SketchFeature
    bool suppressed = false;
    QUuid body; // the body this feature creates (imports; bosses that start a new body)
    ImportParams import;
    PrimitiveParams primitive;
    SurfaceParams surface;
    SheetParams sheet;
    PlasticParams plastic;
    WeldParams weld;
    RibParams rib;
    DomeParams dome;
    CurveParams curve;
    ThreadParams thread;
    EmbossParams emboss;
    JointParams joint;
    DogboneParams dogbone;

    ExtrudeParams extrude;
    RevolveParams revolve;
    FilletParams fillet;
    ChamferParams chamfer;
    ShellParams shell;
    FaceEditParams faceEdit;
    DraftParams draft;
    PlaneParams plane;
    MirrorParams mirror;
    PatternParams pattern;
    HoleParams hole;
    SweepParams sweep;
    LoftParams loft;
    AxisParams axis;
    PointParams point;
    CombineParams combine;
    MoveParams move;
    SplitParams split;
    ScaleParams scale;
    CsysParams csys;
    ConnectionParams connection;
    std::optional<Fitting> fitting;
    std::shared_ptr<const BoardShape> board;
    std::shared_ptr<const BoardFit> boardFit; // connector openings or a board-driven mounting boss
    std::shared_ptr<const RouteGraph> route;
    UnknownParams unknown;

    // Every member above is input; the results of the last rebuild live in the FeatureResult base, which
    // never counts. So a new member is compared without being listed anywhere.
    bool sameInput(const Feature& o) const { return *this == o; }
    // The sketches a sketch-based feature (extrude, revolve, hole, sweep, loft) uses; none for others.
    std::vector<QUuid> sketchesUsed() const {
        switch (type) {
        case FeatureType::SplitBody:
        case FeatureType::SplitFace: return split.sketch.isNull() ? std::vector<QUuid>{} : std::vector{split.sketch};
        case FeatureType::Pattern: return pattern.sketch.isNull() ? std::vector<QUuid>{} : std::vector{pattern.sketch};
        case FeatureType::SheetMetal: return sheet.sketch.isNull() ? std::vector<QUuid>{} : std::vector{sheet.sketch};
        case FeatureType::Weld: return weld.paths;
        case FeatureType::Plastic:
            return plastic.sketch.isNull() ? std::vector<QUuid>{} : std::vector{plastic.sketch};
        case FeatureType::Rib: return {rib.sketch};
        case FeatureType::Emboss: return {emboss.sketch};
        case FeatureType::Curve:
            return curve.kind == CurveKind::Intersection ? std::vector<QUuid>{} : std::vector<QUuid>{curve.sketch};
        case FeatureType::Extrude: return {extrude.sketch};
        case FeatureType::Revolve: return {revolve.sketch};
        case FeatureType::Hole: return {hole.sketch};
        case FeatureType::Primitive:
            if (primitive.kind == PrimitiveKind::Pipe && !primitive.path.isNull()) {
                return {primitive.path};
            }
            return {};
        case FeatureType::Surface: return with(surface.sketches, surface.rails);
        case FeatureType::Sweep: return {sweep.profile, sweep.path};
        case FeatureType::Loft: return with(loft.profiles, loft.rails);
        default: return {};
        }
    }

private:
    static std::vector<QUuid> with(std::vector<QUuid> ids, const std::vector<QUuid>& more) {
        ids.insert(ids.end(), more.begin(), more.end());
        return ids;
    }

    // Member by member, the FeatureResult base included (always equal); use sameInput().
    bool operator==(const Feature&) const = default;
};

// What the part is made of. An empty name means no material: mass properties then show volume
// and area only.
struct Material {
    QString name;
    double density = 0.0; // g/cm³

    bool isSet() const { return !name.isEmpty() && density > 0.0; }
    bool operator==(const Material&) const = default;
};

// An equation (PLAN.md 6.4): `target` is a global variable ("Width") or a model value
// ("Sketch1.D1", "Extrude1.Depth"); see doc/Equations.h.
struct Equation {
    QString target;
    QString expression;
    // Rebuild output
    QString valueText; // the value worked out, in the part's units
    QString error;     // why it could not be (then it changed nothing)

    bool sameInput(const Equation& o) const { return target == o.target && expression == o.expression; }
};

// A point or a coordinate system feature, independent of the faces of the body.
struct DatumRef {
    QUuid feature;
    std::string element; // point, frame, origin, x/y/z or xy/yz/zx
    bool operator==(const DatumRef&) const = default;
};

struct ExternalReference {
    enum class Kind { Support, Projection, Limit, Route, BoardFit };
    Kind kind = Kind::Support;
    QUuid id = QUuid::createUuid();
    QUuid feature;
    QUuid assembly, owner, source, sourceFile; // first occurrence in the owning assembly
    struct Step {
        QUuid component, file;
        bool operator==(const Step&) const = default;
    };
    std::vector<Step> inside; // further occurrences inside the source, outside in
    DatumRef datum;
    QString component, datumName; // what the source and the feature `datum` names are called, as last seen
    kernel::FaceRef face;
    std::vector<kernel::EdgeRef> edges; // Projection: these, or with a `face` all of its edges as they are now
    int standard = -1;
    QUuid plane;
    std::vector<int> curves; // of the sketch, for `edges`; 0 where one was deleted from it
    double offset = 0;
    bool frozen = false;
    QString status; // empty outside the assembly, never saved
    bool failed = false; // it could not follow its source; `status` says why. Never saved

    bool operator==(const ExternalReference&) const = default;
};

struct Configuration {
    QString name;
    QMap<QString, QString> cells; // missing cells inherit the part
    bool operator==(const Configuration&) const = default;
};

// The part values hidden by the active row. Recreated at rebuild and never serialised.
struct ConfigurationBase {
    QMap<QString, double> dimensions;
    QMap<QUuid, bool> suppression;
    QMap<QString, std::optional<QString>> properties;
    std::optional<Material> material;
};

// The editable state of a part document. Undo/redo snapshots this whole struct.
struct PartModel {
    // Identifies the part file, so assemblies can find it after it moved (PLAN.md 9.1). Files from
    // before file ids get one when they are next saved.
    QUuid fileId = QUuid::createUuid();
    std::vector<Feature> features;       // the history, in order
    std::vector<ExternalReference> external;
    std::vector<SketchFeature> sketches; // sketch data (their history entries are in `features`)
    std::vector<Body> bodies;            // rebuild output, with the user's names/colours
    std::vector<Body> awayBodies;        // names/colours of those a rolled back or suppressed feature makes
    std::vector<BuiltPlane> planes;      // rebuild output: the reference planes that built
    std::vector<BuiltAxis> axes;         // ... the reference axes
    std::vector<BuiltPoint> points;      // ... the reference points
    std::vector<BuiltCsys> csystems;     // ... and the coordinate systems
    std::vector<BuiltConnection> connections; // ... the connection points
    std::vector<BuiltThread> threads;    // ... and the cosmetic threads of tapped holes
    std::vector<BuiltCurve> curves;      // ... and the curves in space
    std::vector<kernel::SheetBend> bends; // the current sheet body, after all cuts and moves
    std::shared_ptr<const kernel::FlatPattern> flat;
    int rollback = -1;                   // features from this index on are rolled back (-1: none)
    bool stored = false;                 // what the features made came with the file: rebuild() takes it as it is
    // A component made from another kind of document can remake its solids after its linked sketches change.
    // Only on the assembly's working copy, never part of a saved part or its history.
    std::function<std::shared_ptr<PartModel>(const PartModel&)> afterLinks;
    Units units;
    Material material;
    Scan scan; // measured points, shared by undo steps and excluded from the solid
    std::optional<QColor> color; // the part's appearance: the colour of bodies without one of their own
    Scene scene;
    std::vector<CustomProperty> properties; // in the user's order
    ElectricalData electrical;
    QMap<QString, SectionSpec> sections;
    std::vector<Configuration> configurations{{QStringLiteral("Default"), {}}};
    QString activeConfiguration = QStringLiteral("Default");
    ConfigurationBase baseValues;
    QString configurationError;
    std::vector<Equation> equations; // in the order the user wrote them
    int importCount = 0;  // numbering for "Imported1", ...
    int sketchCount = 0;  // "Sketch1", ...
    int extrudeCount = 0; // "Extrude1", ...
    int cutCount = 0;     // "ExtrudeCut1", ...
    int revolveCount = 0;    // "Revolve1", ...
    int revolveCutCount = 0; // "RevolveCut1", ...
    int filletCount = 0;     // "Fillet1", ...
    int chamferCount = 0;    // "Chamfer1", ...
    int shellCount = 0;      // "Shell1", ...
    int draftCount = 0;      // "Draft1", ...
    int planeCount = 0;      // "Plane1", ...
    int mirrorCount = 0;     // "Mirror1", ...
    int linearPatternCount = 0;   // "LinearPattern1", ...
    int circularPatternCount = 0; // "CircularPattern1", ...
    int curvePatternCount = 0, fillPatternCount = 0;
    int holeCount = 0;            // "Hole1", ...
    int sweepCount = 0;           // "Sweep1", ...
    int sweepCutCount = 0;        // "SweepCut1", ...
    int loftCount = 0;            // "Loft1", ...
    int loftCutCount = 0;         // "LoftCut1", ...
    int axisCount = 0;            // "Axis1", ...
    int pointCount = 0;           // "Point1", ...
    int combineCount = 0;         // "Combine1", ...
    int moveCount = 0;            // "Move1", "Copy2", ...
    int csysCount = 0;            // "Coordinate System1", ...
    int boardCount = 0;
    struct PlacedPrint {
        std::shared_ptr<const BoardPrint> print;
        gp_Trsf at;
    };
    std::vector<PlacedPrint> prints; // on the faces of the circuit boards in it, for views
    int openingsCount = 0;
    int routeCount = 0;
    std::shared_ptr<const RouteDefaults> routeDefaults;
    int connectionCount = 0, clipCount = 0; // "Connection1", "Clip1", ...
    std::array<int, primitiveNames.size()> primitiveCounts{};
    std::array<int, sheetNames.size()> sheetCounts{};
    std::array<int, faceEditNames.size()> faceEditCounts{};
    std::array<int, plasticNames.size()> plasticCounts{};
    std::array<int, weldNames.size()> weldCounts{};
    int ribCount = 0, webCount = 0, domeCount = 0;
    int helixCount = 0, spiralCount = 0, projectedCount = 0, intersectionCount = 0; // "Helix1", "Projected Curve1", ...
    int threadCount = 0;
    int embossCount = 0, engraveCount = 0;
    int jointCount = 0, dogboneCount = 0;
    int splitBodyCount = 0, splitFaceCount = 0, scaleCount = 0;
    std::array<int, surfaceNames.size()> surfaceCounts{};
    // Data of add-ons (ADR 0009), kept as read and written back unchanged when the add-on that
    // owns it is not installed: the "addons" object of model.json (as JSON text) and the files
    // under addons/ in the part file.
    std::string addonData;
    std::vector<std::pair<QString, QByteArray>> addonFiles;

    Body* body(const QUuid& id) {
        for (Body& b : bodies) {
            if (b.id == id) {
                return &b;
            }
        }
        return nullptr;
    }
    const Body* body(const QUuid& id) const { return const_cast<PartModel*>(this)->body(id); }

    SketchFeature* sketch(const QUuid& id) {
        for (SketchFeature& s : sketches) {
            if (s.id == id) {
                return &s;
            }
        }
        return nullptr;
    }
    const SketchFeature* sketch(const QUuid& id) const { return const_cast<PartModel*>(this)->sketch(id); }

    Feature* feature(const QUuid& id) {
        for (Feature& f : features) {
            if (f.id == id) {
                return &f;
            }
        }
        return nullptr;
    }
    const Feature* feature(const QUuid& id) const { return const_cast<PartModel*>(this)->feature(id); }
    // A part on a circuit board: it is bought, so a drawing of the board shows it but says nothing about its sizes.
    bool isFitted(const Body& body) const {
        const Feature* f = feature(body.feature);
        return f && f->board && f->body != body.id;
    }
    int featureIndex(const QUuid& id) const {
        for (size_t i = 0; i < features.size(); ++i) {
            if (features[i].id == id) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
    // The feature that uses a sketch (it shows the sketch as its child in the tree), if any.
    const Feature* consumerOf(const QUuid& sketch) const {
        for (const Feature& f : features) {
            if (sketch.isNull()) {
                continue;
            }
            for (const QUuid& used : f.sketchesUsed()) {
                if (used == sketch) {
                    return &f;
                }
            }
        }
        return nullptr;
    }
    // Display name of a history entry.
    QString featureName(const Feature& f) const {
        if (f.type == FeatureType::Sketch) {
            const SketchFeature* s = sketch(f.id);
            return s ? s->name : f.name;
        }
        return f.name;
    }
    const BuiltConnection* connection(const QUuid& id) const {
        for (const BuiltConnection& c : connections) {
            if (c.id == id) {
                return &c;
            }
        }
        return nullptr;
    }
    // What a reference point, a coordinate system or a connection point comes from, which for the connectors of a board is the
    // board, and what people call it.
    const Feature* makerOf(const QUuid& datum) const {
        const BuiltConnection* c = connection(datum);
        return feature(c && !c->owner.isNull() ? c->owner : datum);
    }
    QString datumName(const QUuid& datum) const {
        if (const BuiltConnection* c = connection(datum); c && !c->name.isEmpty()) {
            return c->name;
        }
        const Feature* f = makerOf(datum);
        return f ? featureName(*f) : QString();
    }
};

// Adds an imported body (feature + body) to the end of the history.
void addImport(PartModel& model, const TopoDS_Shape& shape, const QString& name, const QString& sourceFile,
               kernel::ShapeColors colors = {});

} // namespace bl::doc
