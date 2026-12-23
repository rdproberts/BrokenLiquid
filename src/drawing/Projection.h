#pragma once

// Drawing views of a model (PLAN.md 6.9, ADR 0004): hidden-line projection into 2D curves, each with
// the model edge or face it came from, and cut faces for section views. Coordinates are the model's
// millimetres seen along the view: the model origin is (0, 0), whatever its size.

#include "drawing/Curves.h"
#include "kernel/Naming.h"

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <array>
#include <atomic>
#include <optional>
#include <string>
#include <vector>

namespace bl::drawing {

enum class Orientation { Front, Back, Left, Right, Top, Bottom, Isometric };
inline constexpr int kOrientations = 7;
const char* orientationName(Orientation o); // "Front"

// Which way a view looks. `normal` points at the viewer, `right` along the sheet's X.
struct ViewAxes {
    gp_Dir normal{0, 0, 1};
    gp_Dir right{1, 0, 0};

    gp_Dir up() const { return normal.Crossed(right); }
    P2 project(const gp_Pnt& p) const;
    P2 project(const gp_Dir& d) const;   // a direction: shorter than 1 unless it lies in the sheet
    double depth(const gp_Pnt& p) const; // larger: nearer to the viewer
    // The model point at `p` on the sheet, `depth` towards the viewer.
    gp_Pnt lift(P2 p, double depth = 0.0) const;
    bool sameAs(const ViewAxes& o) const;
};
ViewAxes axesOf(Orientation o);

enum class LineKind {
    Visible,    // a sharp edge
    Silhouette, // the outline of a curved face
    Tangent,    // an edge between faces that run smoothly into each other
    Hidden,     // sharp edges and outlines behind material
    HiddenSilhouette,
};

struct ViewLine {
    LineKind kind = LineKind::Visible;
    Curve2 curve;
    int body = -1;    // index into Projection::bodies
    TopoDS_Edge edge; // where it comes from; null for silhouettes and lines with no edge found
    TopoDS_Face face; // silhouettes of cylinders, cones and spheres: the curved face

    bool hidden() const { return kind == LineKind::Hidden || kind == LineKind::HiddenSilhouette; }
};

// A face made by cutting (section views), as closed loops.
struct CutFace {
    int body = -1;
    std::vector<std::vector<P2>> loops;
};

struct ProjectionOptions {
    enum class Engine {
        Auto,  // exact, unless that takes too long
        Exact, // curves stay curves
        Mesh,  // from the triangulation: much faster for large models, curves become polylines
    };
    Engine engine = Engine::Auto;
    bool hidden = true;
    bool tangent = true;
    // Cuts the bodies first: what lies on the side its normal points to is taken away.
    std::optional<gp_Pln> section;
    // Of each body, whether it stays whole where the cut runs through it (WholeParts.h); empty: none.
    std::vector<char> whole;
    // Set when the user stops the views being worked out (kernel::setStopCheck), here or in another one that
    // shares it: the lines then come from the mesh.
    std::atomic<bool>* stopped = nullptr;
};

struct Projection {
    std::vector<kernel::NamedShape> bodies; // what is drawn: those given, or cut by the section plane
    std::vector<int> source;                // of each, its index in the bodies given (a section may remove some)
    std::vector<ViewLine> lines;
    std::vector<CutFace> cuts;
    Box2 box; // of everything drawn
    bool exact = true;
    std::string error; // why it, or part of it, could not be projected
    double seconds = 0.0; // it took
    bool stopped = false; // from the mesh because the user stopped the exact lines
};

// A projection as a drawing's file keeps it: its lines without the bodies they come from.
struct StoredProjection {
    // Of the bodies and options it was made from; and of each line the numbers of its edge and its face in
    // the body as drawn (0: none).
    std::string key;
    std::vector<std::array<int, 2>> from;
    std::vector<int> edges; // of each body as drawn, how many it has
};

// The names cut faces get in a section view's bodies start with this.
inline constexpr const char* kSectionKey = "section";

// Projects the bodies. Does not change them and can run on any thread; several projections of the
// same bodies can run at once.
Projection project(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes,
                   const ProjectionOptions& options = {});

// What project() makes depends on this alone: the same for the same shapes, wherever they were built.
std::string projectionKey(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, const ProjectionOptions& options);
StoredProjection stored(const Projection& projection, std::string key);
// The projection of these bodies from its lines `kept` (as in a file) and `from`; nullopt when they are of others.
std::optional<Projection> restored(const std::vector<kernel::NamedShape>& bodies, const ProjectionOptions& options,
                                   const Projection& kept, const StoredProjection& from);

// The cut outline of a developed sheet, without seams between tangent faces.
Projection flatProjection(const kernel::NamedShape& blank, const ViewAxes& axes);

// A model edge as it looks in a view: a line, an arc or a polyline; nullopt when it is seen end on.
std::optional<Curve2> projectEdge(const TopoDS_Edge& edge, const ViewAxes& axes, double deflection);

} // namespace bl::drawing
