#pragma once

// What the projection does with the kernel's raw hidden-line output (Projection.cpp): recognises lines
// and arcs, finds the model edge behind each drawn line, draws each place once and joins pieces.

#include "drawing/Projection.h"

#include <utility>
#include <vector>

namespace bl::drawing {

// A polyline that is really a line or an arc, as that (circles seen at an angle and much imported
// geometry come as splines); otherwise the polyline.
Curve2 simplified(std::vector<P2> points, double tolerance);

// A face's outward direction beside an edge of it, `t` of the way along; nullopt where it has none.
std::optional<gp_Dir> normalBeside(const TopoDS_Edge& edge, const TopoDS_Face& face, double t);

// Whether two faces run into each other at an edge without a corner.
bool smoothAt(const TopoDS_Edge& edge, const TopoDS_Face& a, const TopoDS_Face& b);

// Boxes in a grid, for "what could lie here" without looking at everything.
class BoxGrid {
public:
    BoxGrid(const Box2& area, double margin);
    void add(int id, const Box2& box);
    // Calls f(id) for every box that may overlap `box`, once each.
    template <typename F>
    void near(const Box2& box, F f) {
        ++m_round;
        visit(box, [&](std::vector<int>& cell) {
            for (int id : cell) {
                if (m_seen[id] != m_round) {
                    m_seen[id] = m_round;
                    f(id);
                }
            }
        });
    }

private:
    static constexpr int kCells = 48;
    static int cellAt(double v, double from, double size);
    template <typename F>
    void visit(const Box2& box, F f) {
        const int y1 = cellAt(box.y1, m_area.y0, m_dy), x1 = cellAt(box.x1, m_area.x0, m_dx);
        for (int y = cellAt(box.y0, m_area.y0, m_dy); y <= y1; ++y) {
            for (int x = cellAt(box.x0, m_area.x0, m_dx); x <= x1; ++x) {
                f(m_cells[y * kCells + x]);
            }
        }
    }

    Box2 m_area;
    double m_dx, m_dy;
    std::vector<std::vector<int>> m_cells;
    std::vector<int> m_seen;
    int m_round = 0;
};

// Which model edge (or, for outlines, which cylinder, cone or sphere) a drawn line is (ADR 0004): the one
// whose projection it lies on; of several in one line of sight, the nearest to the viewer.
class SourceFinder {
public:
    SourceFinder(const std::vector<kernel::NamedShape>& bodies, const ViewAxes& axes, double tolerance, const Box2& area);
    void find(ViewLine& line); // fills in body and edge or face
    // The same for a line that may run along several edges: what each stretch of it is.
    std::vector<ViewLine> findAll(ViewLine line);
    // Whether a smooth edge or a seam that `line` lies on is the outline of its faces: there the
    // surface runs along the line of sight. The kernel does not report those as outlines.
    bool onOutline(const ViewLine& line);

    enum class Sort {
        Corner,
        Smooth, // two faces run into each other
        Seam,   // the same surface goes on
    };
    // What the edges along the line are, at most: the kernel also reports smooth edges as corners when
    // the operation that made them did not mark them.
    Sort sortOf(const ViewLine& line);

private:
    struct SeenEdge {
        int body;
        TopoDS_Edge edge;
        TopoDS_Face face; // one it belongs to
        Sort sort;
        std::vector<P2> points;
        std::vector<double> depth;
        Box2 box;
    };
    struct SeenFace {
        int body;
        TopoDS_Face face;
        bool sphere;
        P2 center;       // a point of the axis, or the sphere's centre
        P2 along;        // the axis' direction in the view (unit)
        double radius;
        double slope;    // cones: how much the radius grows along the axis
        double from, to; // the stretch of the axis the face covers
        double depth;
    };
    void addEdge(int body, const TopoDS_Edge& edge, const TopoDS_Face& face, Sort sort);
    void addFace(int body, const TopoDS_Face& face);
    // Calls f(edge, depth where it passes the line's middle) for every edge the line lies on.
    template <typename F>
    void edgesAlong(const ViewLine& line, F f);
    // Where edges that lie on a straight line end, between its own ends.
    std::vector<P2> edgeEndsOn(const Curve2& line);
    void findEdge(ViewLine& line);
    void findFace(ViewLine& line) const;

    ViewAxes m_axes;
    double m_tol;
    BoxGrid m_grid;
    std::vector<SeenEdge> m_edges;
    std::vector<SeenFace> m_faces;
};

// Draws each place once: lines go in by importance, and what an earlier one covers is left out
// (hidden edges behind visible ones, the edges of two parts that touch).
class Overlaps {
public:
    Overlaps(double tolerance, const Box2& area) : m_tol(tolerance), m_grid(area, 2.0 * tolerance) {}
    // The stretches of `c` that nothing accepted so far covers.
    std::vector<Curve2> uncovered(const Curve2& c);
    void accept(const Curve2& c);

private:
    using Stretches = std::vector<std::pair<double, double>>; // in fractions of the curve
    void lineOnLine(const Curve2& c, const Curve2& o, Stretches& taken) const;
    void arcOnArc(const Curve2& c, const Curve2& o, Stretches& taken) const;
    void piecewise(const Curve2& c, const Curve2& o, Stretches& taken) const;

    double m_tol;
    BoxGrid m_grid;
    std::vector<Curve2> m_curves;
    std::vector<Box2> m_boxes;
};

// Joins lines, arcs and polylines of the same kind and source that meet.
void joinPieces(std::vector<ViewLine>& lines, double tolerance);

// Joins short lines of one kind that run on into each other into lines, arcs and polylines, whatever
// their source (the mesh engine's output).
// A line drawn from the mesh along a round or straight edge: as the edge is.
void sharpen(ViewLine& line, const ViewAxes& axes);
void joinChains(std::vector<ViewLine>& lines, double tolerance);

} // namespace bl::drawing
