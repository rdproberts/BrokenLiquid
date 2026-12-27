#pragma once

#include <GProp_GProps.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <array>
#include <string>
#include <vector>

namespace bl::kernel {

struct ShapeStats {
    int solids = 0;
    int shells = 0;
    int faces = 0;
    int edges = 0;
    int vertices = 0;
    double volume = 0.0;    // model units^3
    double area = 0.0;      // model units^2
    std::array<double, 6> bbox{}; // xmin, ymin, zmin, xmax, ymax, zmax. No plain array: `auto` makes a pointer of one
    bool valid = false;     // BRepCheck_Analyzer result
};

// Topology counts (unique sub-shapes), volume, area, bounding box and validity.
ShapeStats computeStats(const TopoDS_Shape& shape);

// One of those alone, as computeStats gives it, for a query that needs no more (0 on a damaged shape).
double shapeVolume(const TopoDS_Shape& shape);
double shapeArea(const TopoDS_Shape& shape);
std::array<double, 6> shapeBounds(const TopoDS_Shape& shape); // xmin, ymin, zmin, xmax, ymax, zmax

// Volume and surface properties of a shape. Fixed-order integration is exact for planes, quadrics
// and polynomial splines but strays by up to a few tenths of a percent on rational curves and
// surfaces (ellipses, conics, imported NURBS): shapes with any are integrated adaptively instead.
void volumeProperties(const TopoDS_Shape& shape, GProp_GProps& props);
void surfaceProperties(const TopoDS_Shape& shape, GProp_GProps& props);

// Whether the kernel's checker finds nothing wrong with the shape. The sub-shapes are checked in
// parallel: on a body of hundreds of faces the check costs more than most features themselves.
bool isValid(const TopoDS_Shape& shape);

// Mass properties of the solids in a shape at a uniform density (PLAN.md 6.7). Lengths are in
// mm, density in g/cm³, mass in g and moments of inertia in g·mm².
struct MassProperties {
    double volume = 0.0;      // mm³
    double area = 0.0;        // mm²
    double mass = 0.0;        // g
    gp_Pnt centre;            // centre of mass (of the volume when the density is 0)
    // Inertia tensor about the centre of mass along the global axes. Off the diagonal are the
    // negated products of inertia (Ixy = -∫(x-cx)(y-cy) dm), so the matrix rotates as a tensor.
    double inertia[3][3] = {};
    double principal[3] = {};  // principal moments about the centre, ascending
    gp_Dir axes[3];            // their axes
    bool hasVolume = false;    // false for shapes without solids (sheets, wires)
};

MassProperties massProperties(const TopoDS_Shape& shape, double densityGPerCm3);

// Check Geometry (PLAN.md 6.9): what the kernel's checker finds wrong with a shape, and the things
// that trouble later features even in a valid shape.
struct GeometryCheck {
    bool valid = true;               // BRepCheck_Analyzer found nothing
    std::vector<std::string> faults; // "Face: self intersecting wire (2)", one line per kind
    int solids = 0;
    int openEdges = 0;               // edges with a face on one side only: the shell has a gap
    int smallEdges = 0;              // edges shorter than the limit given
    double maxTolerance = 0.0;       // largest vertex, edge or face tolerance, mm
    bool ok() const { return valid && openEdges == 0 && smallEdges == 0; }
};

GeometryCheck checkGeometry(const TopoDS_Shape& shape, double smallEdge = 1e-3);

} // namespace bl::kernel
