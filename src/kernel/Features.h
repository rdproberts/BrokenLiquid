#pragma once

// Solid-building blocks behind part features (PLAN.md 6.7): sketch regions turned into planar
// faces, extrusion, and booleans that keep persistent names (ADR 0003).

#include "kernel/Naming.h"
#include "sketch/Operations.h"
#include "sketch/Sketch.h"

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax3.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bl::kernel {

// Long modelling operations (booleans, fillets, chamfers, shells, drafts, sweeps, lofts) ask `check`
// now and then whether to stop, with the seconds they have run; stopped, they fail saying so. It is
// called on the thread doing the work, OCCT's helper threads included. Null (the default): never.
// An operation made of many, as fuseInPairs, counts its seconds from its own start.
using StopCheck = bool (*)(double seconds);
void setStopCheck(StopCheck check);
// For work of our own that takes long: whether to stop now, after `seconds` of it.
bool stopAsked(double seconds);
// While one is alive, the operations of this thread that ask whether to stop are given up `seconds` after it was
// made, all together, and fail as if they could not be done.
class TimeLimit {
public:
    explicit TimeLimit(double seconds);
    ~TimeLimit();
    TimeLimit(const TimeLimit&) = delete;
    TimeLimit& operator=(const TimeLimit&) = delete;
    bool ranOut() const;

private:
    std::optional<std::chrono::steady_clock::time_point> m_outer;
};
// When this thread's operation started and when its TimeLimit ends, to put back after a fault (Faults.h).
class OperationClocks {
public:
    OperationClocks();
    void restore() const;

private:
    std::optional<std::chrono::steady_clock::time_point> m_start, m_limitEnd;
};

// A sketch's regions as faces on its plane. Every boundary edge remembers the sketch curve it came
// from, which names the faces a feature sweeps from it.
struct Profile {
    std::vector<TopoDS_Face> faces;
    std::vector<std::pair<TopoDS_Edge, sketch::Id>> edges;

    bool empty() const { return faces.empty(); }
};

// Regions a feature uses when none are picked: the even-odd rule, as for a sketch with nested
// contours (outer contour minus its islands, islands inside islands again, ...).
std::vector<int> defaultRegions(const sketch::Contours& contours);

// Faces on `plane` for the given regions of `contours` (found in `sketch`). `error` says why the
// result is empty.
Profile buildProfile(const sketch::Sketch& sketch, const gp_Ax3& plane, const sketch::Contours& contours,
                     const std::vector<int>& regions, std::string* error = nullptr);

// The solid swept by the profile `length` mm along `direction` (normally the sketch normal, or
// its reverse). Faces are named "<feature>/Side(<sketchKey>:<curve id>)", "<feature>/StartCap"
// (on the profile) and "<feature>/EndCap".
NamedShape extrude(const Profile& profile, const gp_Dir& direction, double length, const std::string& feature,
                   const std::string& sketchKey, std::string* error = nullptr);

// Booleans that carry the names of both inputs into the result. On failure the result is null and
// `error` explains.
// Revolves the profile about `axis` by `angle` radians (2 pi: a full turn, no caps). Faces are
// named like extrude faces: "<feature>/Side(<sketch>:<curve>)", "<feature>/StartCap", "/EndCap".
NamedShape revolve(const Profile& profile, const gp_Ax1& axis, double angle, const std::string& feature,
                   const std::string& sketchKey, std::string* error = nullptr);

// Rounds `edges` of `body` with a constant radius, or one that runs evenly from `radius` at the start
// of each chain of edges to `endRadius` at its end (when that is above zero). Edges tangent to a
// picked edge are rounded too (OCCT follows smooth chains). New faces: "<feature>/Blend(<edge
// name>)", corners "<feature>/Corner(...)". With a `setback` above zero, corners where three or more
// of the edges meet are set back that far (see setbackCorners).
NamedShape fillet(const NamedShape& body, const std::vector<TopoDS_Edge>& edges, double radius,
                  const std::string& feature, std::string* error = nullptr, double endRadius = 0.0,
                  double setback = 0.0);

// True when `edge` (an edge of `body`) is a corner between two faces: not a seam, not degenerate,
// and the faces do not run on smoothly across it. Fillets and chamfers of whole faces take these.
bool sharpEdge(const TopoDS_Shape& body, const TopoDS_Edge& edge);

// One edge to chamfer; `face` (one of the two faces at the edge) takes `distance1` when the two
// distances differ.
struct ChamferEdge {
    TopoDS_Edge edge;
    TopoDS_Face face;
};
// Bevels `edges` of `body`: equal setback `distance1` when `distance2` <= 0, otherwise distance1 on
// each edge's `face` and distance2 on the other face. New faces: "<feature>/Chamfer(<edge name>)".
NamedShape chamfer(const NamedShape& body, const std::vector<ChamferEdge>& edges, double distance1,
                   double distance2, const std::string& feature, std::string* error = nullptr);
// Bevels `edges` of `body` by a setback `distance` on each edge's `face` and an `angleDegrees`
// (0 to 90, not inclusive) between the new face and that face. Names as for chamfer().
NamedShape chamferAngle(const NamedShape& body, const std::vector<ChamferEdge>& edges, double distance,
                        double angleDegrees, const std::string& feature, std::string* error = nullptr);

// Hollows `body` out into walls `thickness` thick, leaving `openFaces` (faces of `body`, at least one)
// open. The walls grow inwards, or outwards (the body gets bigger) when `outward`. The body's faces
// keep their names (an open face's name moves to the rim left around the opening), and the offset
// of each face is "<feature>/Wall(<face name>)".
NamedShape shell(const NamedShape& body, const std::vector<TopoDS_Face>& openFaces, double thickness, bool outward,
                 const std::string& feature, std::string* error = nullptr);

// Extend an analytic cutting face for an extrusion ending at its surface.
TopoDS_Face extendedFace(const TopoDS_Face& face, const gp_Pnt& centre, double reach);

// The part of `prism` (an extrusion whose caps are named "<feature>/StartCap" and "/EndCap") from
// its start to where it first meets `surface`. The surface is extended to cut right across (a plane
// far out, a cylinder, cone, sphere or torus all round); other surfaces are used as they are. The
// faces keep their names and the cut faces are the new "<feature>/EndCap". Null, with `error`, if
// the surface does not cut right across the prism.
NamedShape trimByFace(const NamedShape& prism, const TopoDS_Face& surface, const std::string& feature,
                      std::string* error = nullptr);

// Tilts `faces` (faces of `body`: flat, cylindrical or conical) by `angleDegrees` about the lines
// where they cross the `neutral` plane, so the body gets narrower on the side of the plane that
// `pull` points to (wider for a negative angle). Faces tangent to a picked face tilt with it. The
// faces keep their names.
NamedShape draft(const NamedShape& body, const std::vector<TopoDS_Face>& faces, const gp_Pln& neutral,
                 const gp_Dir& pull, double angleDegrees, const std::string& feature, std::string* error = nullptr);

// Drafts the `sides` of an extrusion, as draft() does. What grows into each other is joined; sides that
// would run through each other or close to a point before the end are refused.
NamedShape draftExtrusion(const NamedShape& extrusion, const std::vector<TopoDS_Face>& sides, const gp_Pln& neutral,
                          const gp_Dir& pull, double angleDegrees, const std::string& feature, std::string* error = nullptr);

// The path of a sweep: the sketch's non-construction lines, arcs and circles on `plane`, joined
// end to end into one wire. Null, with `error`, if they do not make a single chain.
TopoDS_Wire pathWire(const sketch::Sketch& sketch, const gp_Ax3& plane, std::string* error = nullptr);
TopoDS_Wire pathWire(const std::vector<TopoDS_Edge>& edges, std::string* error = nullptr);
// The sketch's non-construction lines, arcs, circles and other curves as edges on `plane`, as they
// are (not joined). May throw Standard_Failure.
std::vector<TopoDS_Edge> sketchEdges(const sketch::Sketch& sketch, const gp_Ax3& plane);

// A circular section normal to a path, mitred at sharp bends.
NamedShape roundSweep(const TopoDS_Wire& path, double radius, const std::string& feature,
                      const std::string& side, std::string* error, bool helix = false);

// The solid the profile sweeps along `path`: each face keeping its angle to the path or, with
// `keepNormal`, facing the same way all along (only moved, never turned). Faces are named
// "<feature>/Side(<sketchKey>:<curve id>)", "<feature>/StartCap" (on the profile) and "<feature>/EndCap".
NamedShape sweep(const Profile& profile, const TopoDS_Wire& path, const std::string& feature,
                 const std::string& sketchKey, std::string* error = nullptr, bool keepNormal = false);

// One cross-section of a loft: a sketch's profile (one face, one outer loop) and the sketch's key.
struct LoftSection {
    Profile profile;
    std::string sketchKey;
};
// The solid through the sections in order, with smooth sides (or flat ones between neighbouring
// sections when `ruled`). Faces are named "<feature>/Side(<first sketchKey>:<curve id>)" after
// the first section's edges, "<feature>/StartCap" and "<feature>/EndCap". Between the sections the sides follow the
// `rails`, curves that touch every section.
NamedShape loft(const std::vector<LoftSection>& sections, bool ruled, const std::string& feature,
                std::string* error = nullptr, const std::vector<TopoDS_Wire>& rails = {});

// A drilled hole's shape: a bore, optionally widened at the top by a counterbore (a flat-bottomed
// step) or a countersink (a cone), ending in a drill point or flat.
struct HoleShape {
    enum class Kind { Simple, Counterbore, Countersink };
    Kind kind = Kind::Simple;
    double diameter = 6.6;
    double depth = 10.0;          // of the full diameter, from the top
    double tipAngle = 118.0;      // degrees across the drill point; 0: flat bottom
    double counterboreDiameter = 11.0;
    double counterboreDepth = 6.4;
    double countersinkDiameter = 13.7;
    double countersinkAngle = 90.0; // degrees across the cone
};

// The solid a hole removes, its top centred on `axis`'s location and going along its direction.
// Faces are named "<prefix>/Top", "/Counterbore", "/CounterboreFloor", "/Countersink", "/Wall",
// "/Bottom" or "/Tip". Null, with `error`, if the sizes do not make a hole.
NamedShape holeSolid(const gp_Ax1& axis, const HoleShape& hole, const std::string& prefix,
                     std::string* error = nullptr);

// `shape` moved (or mirrored) by `trsf`, each face named by `rename` from its old name.
NamedShape transformed(const NamedShape& shape, const gp_Trsf& trsf,
                       const std::function<std::string(const std::string&)>& rename, std::string* error = nullptr);

// A mirror image of `body` about `plane` (through its location, square to its main direction).
// Each face is named "<feature>/Mirror(<name>)" after the face it is the image of.
NamedShape mirrored(const NamedShape& body, const gp_Ax2& plane, const std::string& feature,
                    std::string* error = nullptr);

// The faces of `shape` whose names start with `prefix` (e.g. "<feature>/"), as one compound.
TopoDS_Shape facesNamed(const NamedShape& shape, const std::string& prefix);

// The largest model: every solid stays within this distance of the origin (1 km) along each
// axis. Far beyond it the modelling library's fixed tolerances make booleans slow enough to hang.
constexpr double kModelLimit = 1e6;
// Whether `shape` stays within kModelLimit of the origin (an empty shape does).
bool withinModelLimit(const TopoDS_Shape& shape);

// The booleans refuse operands beyond the model limit. They merge faces and edges that continue one
// another, unless `simplify` is false (merging the edges round letters of text spoils them).
NamedShape fuse(const NamedShape& a, const NamedShape& b, std::string* error = nullptr, bool simplify = true);
// Whether `shapes` overlap one another far more than rows of neighbours do (going by their bounding
// boxes: more than 8 overlaps a shape), as copies of a body turned about an axis through it.
bool crowded(const std::vector<NamedShape>& shapes);
// The union of `shapes` with all their face names: joined in pairs, then the pairs in pairs, and so
// on. For shapes that are crowded this is much faster than one union of them all, whose time grows
// with the square of the overlaps (30 copies of a box turned about its middle: 1.1 s instead of 14 s).
// Null, with `error`, if a union fails.
NamedShape fuseInPairs(std::vector<NamedShape> shapes, std::string* error = nullptr);
// `body` with the pieces of one surface that lie side by side made one face again, which a union leaves
// apart where it could not. The body itself if that fails.
NamedShape joinedFaces(const NamedShape& body);
NamedShape cut(const NamedShape& body, const NamedShape& tool, std::string* error = nullptr, bool simplify = true);
// What `a` and `b` share (null result shape when nothing).
NamedShape common(const NamedShape& a, const NamedShape& b, std::string* error = nullptr);

// Do two shapes touch or overlap?
bool touches(const TopoDS_Shape& a, const TopoDS_Shape& b);
// How much smaller `after` is than `before` it (mm³), from the faces that are not the same in both. `scale` gets
// the size of what was added up, for telling a difference from rounding.
double removedVolume(const TopoDS_Shape& before, const TopoDS_Shape& after, double* scale = nullptr);
// Does the shape hold any solid?
bool hasSolid(const TopoDS_Shape& shape);

} // namespace bl::kernel
