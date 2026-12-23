#pragma once

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <array>
#include <vector>

namespace bl::kernel {

// Convex faces have positive principal curvatures, in inverse millimetres.
struct Curvature {
    double minimum;
    double maximum;
    double mean() const { return (minimum + maximum) / 2; }
    double gaussian() const { return minimum * maximum; }
};

enum class CurvatureKind { Mean, Gaussian, Minimum, Maximum };
Curvature curvatureAt(const TopoDS_Face& face, double u, double v);

struct CombTooth {
    gp_Pnt point;
    gp_Vec curvature;
};
std::vector<CombTooth> curvatureComb(const TopoDS_Edge& edge, int samples);

struct Field {
    std::vector<gp_Pnt> points;
    std::vector<double> values;
    std::vector<std::array<int, 3>> triangles;
    double minimum = 0;
    double maximum = 0;
    double mean = 0;
    double rms = 0;
};

Field curvatureMap(const TopoDS_Shape& shape, CurvatureKind kind);
// One-way distances to the boundary of the target; with `sides`, less than zero inside it.
// Mean and RMS are weighted by the area of the source mesh.
Field deviation(const TopoDS_Shape& source, const TopoDS_Shape& target, bool sides = false);

enum class DraftGroup { Positive, Negative, Insufficient, Straddling };
using DraftFaces = std::array<std::vector<TopoDS_Face>, 4>;
DraftFaces draftAnalysis(const TopoDS_Shape& shape, const gp_Dir& pull, double angleDegrees);

} // namespace bl::kernel
