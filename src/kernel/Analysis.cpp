#include "kernel/Analysis.h"

#include "kernel/Export.h"
#include "kernel/Mesher.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_UniformAbscissa.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <stdexcept>

namespace bl::kernel {
namespace {

// Evaluate just inside a singular boundary (the poles of a sphere, for example).
BRepLProp_SLProps properties(const BRepAdaptor_Surface& s, double u, double v) {
    BRepLProp_SLProps props(s, u, v, 2, 1e-10);
    if (!props.IsNormalDefined() || !props.IsCurvatureDefined()) {
        constexpr double step = 1e-5;
        props.SetParameters(std::lerp(u, (s.FirstUParameter() + s.LastUParameter()) / 2, step),
                            std::lerp(v, (s.FirstVParameter() + s.LastVParameter()) / 2, step));
    }
    return props;
}

// Nullopt at the tip of a cone and the like: the closer to it, the more the surface curves, without end.
std::optional<Curvature> principal(const BRepAdaptor_Surface& s, double u, double v) {
    auto props = properties(s, u, v);
    if (!props.IsCurvatureDefined()) {
        return std::nullopt;
    }
    if (BRepLProp_SLProps here(s, u, v, 2, 1e-10); !here.IsNormalDefined() || !here.IsCurvatureDefined()) {
        BRepLProp_SLProps further(s, std::lerp(u, (s.FirstUParameter() + s.LastUParameter()) / 2, 1e-4),
                                  std::lerp(v, (s.FirstVParameter() + s.LastVParameter()) / 2, 1e-4), 2, 1e-10);
        const auto most = [](BRepLProp_SLProps& p) { return std::max(std::abs(p.MinCurvature()), std::abs(p.MaxCurvature())); };
        if (!further.IsCurvatureDefined() || most(props) > 3.0 * most(further)) {
            return std::nullopt;
        }
    }
    if (s.Face().Orientation() == TopAbs_REVERSED) {
        return Curvature{props.MinCurvature(), props.MaxCurvature()};
    }
    return Curvature{-props.MaxCurvature(), -props.MinCurvature()};
}

// Mesh a detached copy. Measurements must never change the display mesh
// or the shapes held by an undo step.
template <typename Visit>
void visitFaces(const TopoDS_Shape& shape, Visit visit) {
    if (shape.IsNull() || !TopExp_Explorer(shape, TopAbs_FACE).More()) {
        throw std::runtime_error("Choose a face or a body to analyse.");
    }
    BRepBuilderAPI_Copy copy(shape, true, false);
    const auto tolerance = meshTolerance(shape, MeshQuality::Normal);
    triangulate(copy.Shape(), tolerance.linear, 0.22, false);
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = TopoDS::Face(it.Current());
        TopLoc_Location location;
        const auto triangles = BRep_Tool::Triangulation(TopoDS::Face(copy.ModifiedShape(face)), location);
        if (triangles.IsNull() || !triangles->HasUVNodes()) {
            throw std::runtime_error("A face could not be sampled. Check the body.");
        }
        visit(face, *triangles);
    }
}

// `sample` gives a number, or not a number where there is none (the tip of a cone): those points are left
// out of the figures and take the value beside them.
template <typename Sample>
Field field(const TopoDS_Shape& shape, Sample sample, double spacing = 0) {
    Field result;
    double area = 0;
    visitFaces(shape, [&](const TopoDS_Face& face, const Poly_Triangulation& mesh) {
        const BRepAdaptor_Surface s(face);
        std::vector<gp_Pnt2d> parameters;
        const auto add = [&](const gp_Pnt2d& uv) {
            parameters.push_back(uv);
            const gp_Pnt point = s.Value(uv.X(), uv.Y());
            const double value = sample(s, uv, point);
            if (std::isinf(value)) {
                throw std::runtime_error("A sample on the surface could not be measured.");
            }
            result.points.push_back(point);
            result.values.push_back(value);
            return static_cast<int>(result.points.size()) - 1;
        };
        const int base = static_cast<int>(result.points.size()) - 1;
        for (int i = 1; i <= mesh.NbNodes(); ++i) {
            add(mesh.UVNode(i));
        }
        const auto triangle = [&](int i, int j, int k) {
            const gp_Vec a(result.points[i], result.points[j]), b(result.points[i], result.points[k]);
            const double weight = a.Crossed(b).Magnitude() / 6;
            if (weight == 0) {
                return;
            }
            const auto known = std::ranges::count_if(std::array{i, j, k}, [&](int n) { return !std::isnan(result.values[n]); });
            for (int n : {i, j, k}) {
                const double value = result.values[n];
                if (!std::isnan(value)) {
                    const double share = weight * 3.0 / static_cast<double>(known);
                    result.mean += share * value;
                    result.rms += share * value * value;
                    area += share;
                }
            }
            result.triangles.push_back({i, j, k});
        };
        // A planar face may have only two triangles. For deviation, split
        // long edges too, or even a hole in the middle of a plate can be missed.
        constexpr int maxDepth = 10;
        std::map<std::pair<int, int>, int> midpoints;
        const auto refine = [&](auto& self, int a, int b, int c, int depth) -> void {
            const auto point = [&](int n) -> const gp_Pnt& { return result.points[base + n]; };
            if (spacing > 0 && depth > 0) {
                const double ab = point(a).Distance(point(b)), bc = point(b).Distance(point(c)),
                             ca = point(c).Distance(point(a));
                if (std::max({ab, bc, ca}) > spacing) {
                    if (bc > ab && bc >= ca) {
                        std::swap(a, b);
                        std::swap(b, c);
                    } else if (ca > ab) {
                        std::swap(a, c);
                        std::swap(b, c);
                    }
                    auto& mid = midpoints[std::minmax(a, b)];
                    if (!mid) {
                        const auto uv = (parameters[a - 1].XY() + parameters[b - 1].XY()) / 2;
                        mid = add(gp_Pnt2d(uv)) - base;
                    }
                    self(self, a, mid, c, depth - 1);
                    self(self, mid, b, c, depth - 1);
                    return;
                }
            }
            if (depth == maxDepth) {
                const auto centre = (mesh.UVNode(a).XY() + mesh.UVNode(b).XY() + mesh.UVNode(c).XY()) / 3;
                const int mid = add(gp_Pnt2d(centre));
                triangle(base + a, base + b, mid);
                triangle(base + b, base + c, mid);
                triangle(base + c, base + a, mid);
            } else {
                triangle(base + a, base + b, base + c);
            }
        };
        for (int i = 1; i <= mesh.NbTriangles(); ++i) {
            int a, b, c;
            mesh.Triangle(i).Get(a, b, c);
            if (face.Orientation() == TopAbs_REVERSED) {
                std::swap(a, b);
            }
            refine(refine, a, b, c, maxDepth);
        }
    });
    if (!(area > 0)) {
        throw std::runtime_error("The selected surface has no measurable area.");
    }
    result.minimum = std::numeric_limits<double>::infinity();
    result.maximum = -result.minimum;
    for (const double value : result.values) {
        if (!std::isnan(value)) {
            result.minimum = std::min(result.minimum, value);
            result.maximum = std::max(result.maximum, value);
        }
    }
    for (const auto& t : result.triangles) {
        for (int i = 0; i < 3; ++i) {
            double& value = result.values[t[i]];
            value = !std::isnan(value) ? value : !std::isnan(result.values[t[(i + 1) % 3]]) ? result.values[t[(i + 1) % 3]] : result.values[t[(i + 2) % 3]];
        }
    }
    result.mean /= area;
    result.rms = std::sqrt(result.rms / area);
    std::ranges::replace_if(result.values, [](double value) { return std::isnan(value); }, result.mean);
    return result;
}

} // namespace

Curvature curvatureAt(const TopoDS_Face& face, double u, double v) {
    const std::optional<Curvature> c = principal(BRepAdaptor_Surface(face), u, v);
    if (!c) {
        throw std::runtime_error("The surface has no curvature at this point: it comes to a tip there.");
    }
    return *c;
}

Field curvatureMap(const TopoDS_Shape& shape, CurvatureKind kind) {
    return field(shape, [kind](const auto& s, const gp_Pnt2d& uv, const gp_Pnt&) {
        const std::optional<Curvature> c = principal(s, uv.X(), uv.Y());
        if (!c) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        switch (kind) {
        case CurvatureKind::Mean: return c->mean();
        case CurvatureKind::Gaussian: return c->gaussian();
        case CurvatureKind::Minimum: return c->minimum;
        case CurvatureKind::Maximum: return c->maximum;
        }
        return 0.0;
    });
}

std::vector<CombTooth> curvatureComb(const TopoDS_Edge& edge, int samples) {
    if (samples < 2 || samples > 1000 || edge.IsNull() || BRep_Tool::Degenerated(edge)) {
        throw std::runtime_error("Choose an edge and 2 to 1000 samples.");
    }
    BRepAdaptor_Curve curve(edge);
    GCPnts_UniformAbscissa steps(curve, samples);
    if (!steps.IsDone()) {
        throw std::runtime_error("Cannot space the comb along this edge.");
    }
    std::vector<CombTooth> teeth;
    for (int i = 1; i <= steps.NbPoints(); ++i) {
        gp_Pnt point;
        gp_Vec d1, d2;
        curve.D2(steps.Parameter(i), point, d1, d2);
        const double speed2 = d1.SquareMagnitude();
        if (speed2 <= 1e-20) {
            throw std::runtime_error("The tangent vanishes on this edge.");
        }
        teeth.push_back({point, (d2 - d1 * (d2.Dot(d1) / speed2)) / speed2});
    }
    return teeth;
}

DraftFaces draftAnalysis(const TopoDS_Shape& shape, const gp_Dir& pull, double angleDegrees) {
    if (!(angleDegrees >= 0 && angleDegrees < 90)) {
        throw std::runtime_error("Choose a draft angle from zero to less than 90 degrees.");
    }
    const double threshold = std::sin(angleDegrees * std::numbers::pi / 180);
    DraftFaces groups;
    visitFaces(shape, [&](const TopoDS_Face& face, const Poly_Triangulation& mesh) {
        BRepAdaptor_Surface s(face);
        double lo = 1, hi = -1;
        for (int i = 1; i <= mesh.NbNodes(); ++i) {
            const auto uv = mesh.UVNode(i);
            auto props = properties(s, uv.X(), uv.Y());
            if (!props.IsNormalDefined()) {
                throw std::runtime_error("A face has no defined normal.");
            }
            const double dot = props.Normal().Dot(pull) * (face.Orientation() == TopAbs_REVERSED ? -1 : 1);
            lo = std::min(lo, dot);
            hi = std::max(hi, dot);
        }
        constexpr double tol = 1e-9;
        const auto group = lo < -tol && hi > tol ? DraftGroup::Straddling
                         : lo > tol && lo >= threshold - tol ? DraftGroup::Positive
                         : hi < -tol && hi <= -threshold + tol ? DraftGroup::Negative
                         : DraftGroup::Insufficient;
        groups[static_cast<size_t>(group)].push_back(face);
    });
    return groups;
}

Field deviation(const TopoDS_Shape& source, const TopoDS_Shape& target) {
    if (source.IsNull()) {
        throw std::runtime_error("Choose a source body.");
    }
    if (target.IsNull() || !TopExp_Explorer(target, TopAbs_FACE).More()) {
        throw std::runtime_error("Choose a target body.");
    }
    BRep_Builder builder;
    TopoDS_Compound boundary;
    builder.MakeCompound(boundary);
    for (TopExp_Explorer it(target, TopAbs_FACE); it.More(); it.Next()) {
        builder.Add(boundary, it.Current());
    }
    BRepExtrema_DistShapeShape distance;
    distance.LoadS2(boundary);
    return field(source, [&](const auto&, const gp_Pnt2d&, const gp_Pnt& point) {
        if (source.IsSame(target)) {
            return 0.0;
        }
        distance.LoadS1(BRepBuilderAPI_MakeVertex(point).Vertex());
        if (!distance.Perform() || !distance.IsDone()) {
            throw std::runtime_error("Could not measure the distance to the target.");
        }
        return distance.Value();
    }, meshTolerance(source, MeshQuality::Normal).linear * 60);
}

} // namespace bl::kernel
