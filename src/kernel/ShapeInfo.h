#pragma once

#include <TopoDS_Shape.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

namespace bl::kernel {

struct ShapeStats {
    int solids = 0;
    int shells = 0;
    int faces = 0;
    int edges = 0;
    int vertices = 0;
    double volume = 0.0;    // model units^3
    double area = 0.0;      // model units^2
    double bbox[6] = {};    // xmin, ymin, zmin, xmax, ymax, zmax
    bool valid = false;     // BRepCheck_Analyzer result
};

// Topology counts (unique sub-shapes), volume, area, bounding box and validity.
ShapeStats computeStats(const TopoDS_Shape& shape);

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

} // namespace bl::kernel
