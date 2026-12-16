#include "kernel/MeshSolid.h"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Domain.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepGProp_Vinert.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <ElCLib.hxx>
#include <ElSLib.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GProp_GProps.hxx>
#include <GeomAPI_IntSS.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <GeomAdaptor_Curve.hxx>
#include <Geom_Circle.hxx>
#include <Geom_ConicalSurface.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_Line.hxx>
#include <Geom_Plane.hxx>
#include <Geom_SphericalSurface.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Precision.hxx>
#include <ShapeBuild_ReShape.hxx>
#include <ShapeFix_Edge.hxx>
#include <ShapeFix_Face.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Sphere.hxx>
#include <limits>
#include <map>
#include <math_Gauss.hxx>
#include <math_Jacobi.hxx>
#include <math_Matrix.hxx>
#include <math_Vector.hxx>
#include <numbers>
#include <optional>
#include <set>
#include <unordered_map>

namespace bl::kernel {
namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kMaxFacetAngle = 40.0 * kPi / 180.0; // between neighbouring facets of one curved face
constexpr double kMinFacetAngle = 0.02 * kPi / 180.0;
// Longer than this, and the piece keeps its facets: 2 s, and 0.4 ms a triangle, 30 s at most.
double secondsFor(size_t triangles) {
    return std::min(2.0 + 4e-4 * static_cast<double>(triangles), 30.0);
}
constexpr int kMaxIntersections = 64; // general surface crossings worked out per piece

struct OutOfTime {};

enum class Kind { Plane, Cylinder, Cone, Sphere };

// The surface a face lies on.
struct Surface {
    Kind kind = Kind::Plane;
    gp_Pln plane;
    gp_Ax3 axes; // Cylinder: on the axis; Cone: at the apex, pointing into the cone; Sphere: at the centre
    double radius = 0; // Cylinder, Sphere
    double angle = 0;  // Cone: half its opening angle
};

// Signed distance from the surface, outwards from its axis or centre.
double signedDistance(const Surface& s, const gp_XYZ& p) {
    const gp_XYZ o = s.axes.Location().XYZ();
    const gp_XYZ d = s.axes.Direction().XYZ();
    switch (s.kind) {
    case Kind::Plane:
        return (p - s.plane.Location().XYZ()).Dot(s.plane.Axis().Direction().XYZ());
    case Kind::Cylinder: {
        const gp_XYZ w = p - o;
        return (w - d * w.Dot(d)).Modulus() - s.radius;
    }
    case Kind::Cone: {
        const gp_XYZ w = p - o;
        const double h = w.Dot(d);
        const double rho = (w - d * h).Modulus();
        return rho * std::cos(s.angle) - h * std::sin(s.angle);
    }
    case Kind::Sphere:
        return (p - o).Modulus() - s.radius;
    }
    return 0;
}

double distanceTo(const Surface& s, const gp_XYZ& p) {
    if (s.kind == Kind::Cone && (p - s.axes.Location().XYZ()).Dot(s.axes.Direction().XYZ()) < 0) {
        return (p - s.axes.Location().XYZ()).Modulus(); // the other half of the cone
    }
    return std::abs(signedDistance(s, p));
}

// Levenberg-Marquardt on `x`: makes the residuals `f` gives as small as they go.
void leastSquares(std::vector<double>& x, size_t count,
                  const std::function<void(const std::vector<double>&, std::vector<double>&)>& f) {
    const int k = static_cast<int>(x.size());
    std::vector<double> r(count), r2(count);
    f(x, r);
    double cost = 0;
    for (const double v : r) {
        cost += v * v;
    }
    double lambda = 1e-3;
    std::vector<std::vector<double>> jac(static_cast<size_t>(k), std::vector<double>(count));
    for (int iteration = 0; iteration < 40; ++iteration) {
        for (int j = 0; j < k; ++j) {
            std::vector<double> xp = x;
            const double h = 1e-7 * (1 + std::abs(x[static_cast<size_t>(j)]));
            xp[static_cast<size_t>(j)] += h;
            f(xp, r2);
            for (size_t i = 0; i < count; ++i) {
                jac[static_cast<size_t>(j)][i] = (r2[i] - r[i]) / h;
            }
        }
        math_Matrix a(1, k, 1, k, 0.0);
        math_Vector g(1, k, 0.0);
        for (int p = 0; p < k; ++p) {
            for (size_t i = 0; i < count; ++i) {
                g(p + 1) += jac[static_cast<size_t>(p)][i] * r[i];
            }
            for (int q = p; q < k; ++q) {
                double s = 0;
                for (size_t i = 0; i < count; ++i) {
                    s += jac[static_cast<size_t>(p)][i] * jac[static_cast<size_t>(q)][i];
                }
                a(p + 1, q + 1) = a(q + 1, p + 1) = s;
            }
        }
        bool improved = false;
        double stepSize = 0;
        while (lambda < 1e12) {
            math_Matrix damped = a;
            for (int p = 1; p <= k; ++p) {
                damped(p, p) += lambda * (a(p, p) + 1e-12);
            }
            math_Gauss solver(damped);
            if (!solver.IsDone()) {
                lambda *= 10;
                continue;
            }
            math_Vector step(1, k);
            solver.Solve(-g, step);
            std::vector<double> xn = x;
            stepSize = 0;
            for (int p = 0; p < k; ++p) {
                xn[static_cast<size_t>(p)] += step(p + 1);
                stepSize += std::abs(step(p + 1));
            }
            f(xn, r2);
            double cost2 = 0;
            for (const double v : r2) {
                cost2 += v * v;
            }
            if (cost2 < cost) {
                x = xn;
                r.swap(r2);
                cost = cost2;
                lambda = std::max(lambda / 4, 1e-9);
                improved = true;
                break;
            }
            lambda *= 6;
        }
        if (!improved || stepSize < 1e-13) {
            break;
        }
    }
}

// The direction of least spread of `points` (weighted), and whether the spread is the plain covariance.
gp_XYZ leastSpread(const std::vector<gp_XYZ>& vectors, const std::vector<double>& weights, bool centred) {
    gp_XYZ mean(0, 0, 0);
    double total = 0;
    for (size_t i = 0; i < vectors.size(); ++i) {
        mean += vectors[i] * weights[i];
        total += weights[i];
    }
    mean /= total;
    math_Matrix m(1, 3, 1, 3, 0.0);
    for (size_t i = 0; i < vectors.size(); ++i) {
        const gp_XYZ v = centred ? vectors[i] - mean : vectors[i];
        for (int a = 1; a <= 3; ++a) {
            for (int b = 1; b <= 3; ++b) {
                m(a, b) += weights[i] * v.Coord(a) * v.Coord(b);
            }
        }
    }
    math_Jacobi jacobi(m);
    if (!jacobi.IsDone()) {
        return gp_XYZ(0, 0, 1);
    }
    int smallest = 1;
    for (int i = 2; i <= 3; ++i) {
        if (jacobi.Value(i) < jacobi.Value(smallest)) {
            smallest = i;
        }
    }
    math_Vector v(1, 3);
    jacobi.Vector(smallest, v);
    return gp_XYZ(v(1), v(2), v(3)).Normalized();
}

// Fits a circle to points in a plane (algebraic, then by distances). False when they make none.
bool fitCircle(const std::vector<gp_XY>& points, gp_XY& centre, double& radius) {
    if (points.size() < 3) {
        return false;
    }
    gp_XY mean(0, 0);
    for (const gp_XY& p : points) {
        mean += p;
    }
    mean /= static_cast<double>(points.size());
    math_Matrix a(1, 3, 1, 3, 0.0);
    math_Vector b(1, 3, 0.0);
    for (const gp_XY& q : points) {
        const gp_XY p = q - mean;
        const double row[3] = {p.X(), p.Y(), 1.0};
        const double z = -p.SquareModulus();
        for (int i = 0; i < 3; ++i) {
            b(i + 1) += row[i] * z;
            for (int j = 0; j < 3; ++j) {
                a(i + 1, j + 1) += row[i] * row[j];
            }
        }
    }
    math_Gauss solver(a);
    if (!solver.IsDone()) {
        return false;
    }
    math_Vector s(1, 3);
    solver.Solve(b, s);
    const gp_XY c(-s(1) / 2, -s(2) / 2);
    const double r2 = c.SquareModulus() - s(3);
    if (!(r2 > 0)) {
        return false;
    }
    std::vector<double> x{c.X(), c.Y(), std::sqrt(r2)};
    leastSquares(x, points.size(), [&](const std::vector<double>& v, std::vector<double>& r) {
        for (size_t i = 0; i < points.size(); ++i) {
            r[i] = (points[i] - mean - gp_XY(v[0], v[1])).Modulus() - v[2];
        }
    });
    centre = mean + gp_XY(x[0], x[1]);
    radius = x[2];
    return radius > 0;
}

// Two directions square to `d` and each other.
void across(const gp_XYZ& d, gp_XYZ& e1, gp_XYZ& e2) {
    const gp_Ax3 frame(gp::Origin(), gp_Dir(d));
    e1 = frame.XDirection().XYZ();
    e2 = frame.YDirection().XYZ();
}

// The surfaces through `points` (relative to their centre) that the facets with `normals` (and
// areas) approximate, refined from `start` when given.
std::optional<Surface> fitCylinder(const std::vector<gp_XYZ>& points, const std::vector<gp_XYZ>& normals,
                                   const std::vector<double>& areas, const Surface* start) {
    gp_XYZ d0, p0;
    double r0 = 0;
    if (start) {
        d0 = start->axes.Direction().XYZ();
        p0 = start->axes.Location().XYZ();
        r0 = start->radius;
    } else {
        d0 = leastSpread(normals, areas, false);
        gp_XYZ e1, e2;
        across(d0, e1, e2);
        std::vector<gp_XY> flat;
        for (const gp_XYZ& p : points) {
            flat.emplace_back(p.Dot(e1), p.Dot(e2));
        }
        gp_XY c;
        if (!fitCircle(flat, c, r0)) {
            return std::nullopt;
        }
        p0 = e1 * c.X() + e2 * c.Y();
    }
    gp_XYZ e1, e2;
    across(d0, e1, e2);
    std::vector<double> x{0, 0, 0, 0, r0};
    const auto shape = [&](const std::vector<double>& v, gp_XYZ& at, gp_XYZ& dir) {
        dir = (d0 + e1 * v[2] + e2 * v[3]).Normalized();
        at = p0 + e1 * v[0] + e2 * v[1];
    };
    leastSquares(x, points.size(), [&](const std::vector<double>& v, std::vector<double>& r) {
        gp_XYZ at, dir;
        shape(v, at, dir);
        for (size_t i = 0; i < points.size(); ++i) {
            const gp_XYZ w = points[i] - at;
            r[i] = (w - dir * w.Dot(dir)).Modulus() - v[4];
        }
    });
    gp_XYZ at, dir;
    shape(x, at, dir);
    if (!(x[4] > 0)) {
        return std::nullopt;
    }
    Surface s;
    s.kind = Kind::Cylinder;
    s.axes = gp_Ax3(gp_Pnt(at), gp_Dir(dir));
    s.radius = x[4];
    return s;
}

std::optional<Surface> fitCone(const std::vector<gp_XYZ>& points, const std::vector<gp_XYZ>& normals,
                               const std::vector<double>& areas, const std::vector<gp_XYZ>& centres,
                               const Surface* start) {
    gp_XYZ d0, apex0;
    double a0 = 0;
    if (start) {
        d0 = start->axes.Direction().XYZ();
        apex0 = start->axes.Location().XYZ();
        a0 = start->angle;
    } else {
        // The facets' normals lie round a circle on the unit sphere, about the axis.
        d0 = leastSpread(normals, areas, true);
        gp_XYZ mean(0, 0, 0);
        double total = 0;
        for (size_t i = 0; i < normals.size(); ++i) {
            mean += normals[i] * areas[i];
            total += areas[i];
        }
        mean /= total;
        const double s = mean.Dot(d0);
        if (std::abs(s) < 0.02 || std::abs(s) > 0.995) {
            return std::nullopt; // a cylinder or a plane
        }
        // The apex: nearest to the planes of all the facets.
        math_Matrix a(1, 3, 1, 3, 0.0);
        math_Vector b(1, 3, 0.0);
        for (size_t i = 0; i < normals.size(); ++i) {
            const gp_XYZ& n = normals[i];
            const double nc = n.Dot(centres[i]);
            for (int p = 1; p <= 3; ++p) {
                b(p) += areas[i] * n.Coord(p) * nc;
                for (int q = 1; q <= 3; ++q) {
                    a(p, q) += areas[i] * n.Coord(p) * n.Coord(q);
                }
            }
        }
        math_Gauss solver(a);
        if (!solver.IsDone()) {
            return std::nullopt;
        }
        math_Vector apex(1, 3);
        solver.Solve(b, apex);
        apex0 = gp_XYZ(apex(1), apex(2), apex(3));
        double along = 0;
        for (const gp_XYZ& p : points) {
            along += (p - apex0).Dot(d0);
        }
        if (along < 0) {
            d0.Reverse();
        }
        double sum = 0;
        for (const gp_XYZ& p : points) {
            const gp_XYZ w = p - apex0;
            const double h = w.Dot(d0);
            sum += std::atan2((w - d0 * h).Modulus(), h);
        }
        a0 = sum / static_cast<double>(points.size());
    }
    gp_XYZ e1, e2;
    across(d0, e1, e2);
    std::vector<double> x{0, 0, 0, 0, 0, a0};
    const auto shape = [&](const std::vector<double>& v, gp_XYZ& apex, gp_XYZ& dir) {
        dir = (d0 + e1 * v[3] + e2 * v[4]).Normalized();
        apex = apex0 + gp_XYZ(v[0], v[1], v[2]);
    };
    leastSquares(x, points.size(), [&](const std::vector<double>& v, std::vector<double>& r) {
        gp_XYZ apex, dir;
        shape(v, apex, dir);
        const double c = std::cos(v[5]), s = std::sin(v[5]);
        for (size_t i = 0; i < points.size(); ++i) {
            const gp_XYZ w = points[i] - apex;
            const double h = w.Dot(dir);
            r[i] = (w - dir * h).Modulus() * c - h * s;
        }
    });
    gp_XYZ apex, dir;
    shape(x, apex, dir);
    if (!(x[5] > 0.5 * kPi / 180) || !(x[5] < 89.5 * kPi / 180)) {
        return std::nullopt;
    }
    Surface s;
    s.kind = Kind::Cone;
    s.axes = gp_Ax3(gp_Pnt(apex), gp_Dir(dir));
    s.angle = x[5];
    return s;
}

std::optional<Surface> fitSphere(const std::vector<gp_XYZ>& points, const Surface* start) {
    std::vector<double> x(4);
    if (start) {
        const gp_XYZ c = start->axes.Location().XYZ();
        x = {c.X(), c.Y(), c.Z(), start->radius};
    } else {
        // |p|² = 2 c.p + k
        math_Matrix a(1, 4, 1, 4, 0.0);
        math_Vector b(1, 4, 0.0);
        for (const gp_XYZ& p : points) {
            const double row[4] = {2 * p.X(), 2 * p.Y(), 2 * p.Z(), 1.0};
            for (int i = 0; i < 4; ++i) {
                b(i + 1) += row[i] * p.SquareModulus();
                for (int j = 0; j < 4; ++j) {
                    a(i + 1, j + 1) += row[i] * row[j];
                }
            }
        }
        math_Gauss solver(a);
        if (!solver.IsDone()) {
            return std::nullopt;
        }
        math_Vector s(1, 4);
        solver.Solve(b, s);
        const double r2 = s(4) + s(1) * s(1) + s(2) * s(2) + s(3) * s(3);
        if (!(r2 > 0)) {
            return std::nullopt;
        }
        x = {s(1), s(2), s(3), std::sqrt(r2)};
    }
    leastSquares(x, points.size(), [&](const std::vector<double>& v, std::vector<double>& r) {
        for (size_t i = 0; i < points.size(); ++i) {
            r[i] = (points[i] - gp_XYZ(v[0], v[1], v[2])).Modulus() - v[3];
        }
    });
    if (!(x[3] > 0)) {
        return std::nullopt;
    }
    Surface s;
    s.kind = Kind::Sphere;
    s.axes = gp_Ax3(gp_Pnt(x[0], x[1], x[2]), gp::DZ());
    s.radius = x[3];
    return s;
}

Surface moved(Surface s, const gp_XYZ& by) {
    s.axes.SetLocation(gp_Pnt(s.axes.Location().XYZ() + by));
    s.plane.SetLocation(gp_Pnt(s.plane.Location().XYZ() + by));
    return s;
}

// A face to be: its triangles and the surface they lie on.
struct Region {
    Surface surface;
    std::vector<int> triangles;
};

class Recogniser {
public:
    Recogniser(const std::vector<gp_Pnt>& nodes, std::vector<std::array<int, 3>> triangles)
        : m_nodes(nodes), m_tris(std::move(triangles)),
          m_deadline(std::chrono::steady_clock::now() +
                     std::chrono::milliseconds(static_cast<int>(secondsFor(m_tris.size()) * 1000))) {}

    TopoDS_Shape run();

private:
    // Triangles in one plane: the pieces curved faces are made of.
    struct Atom {
        std::vector<int> triangles;
        std::vector<int> corners;
        gp_Pln plane;
        double area = 0;
        std::map<int, std::vector<int>> sides; // the half-edges facing each neighbour
    };

    const std::vector<gp_Pnt>& m_nodes;
    std::vector<std::array<int, 3>> m_tris;
    std::chrono::steady_clock::time_point m_deadline;
    std::vector<int> m_twin;      // half-edge 3t+k runs from corner k of triangle t to corner k+1
    std::vector<gp_XYZ> m_normal; // unit, out of the body
    std::vector<double> m_area;
    std::vector<Atom> m_atoms;
    std::vector<int> m_atomOf; // triangle -> atom
    std::vector<int> m_region; // triangle -> region
    std::vector<Region> m_regions;
    double m_size = 0, m_planeTol = 0, m_fitTol = 0;

    int from(int h) const { return m_tris[static_cast<size_t>(h / 3)][static_cast<size_t>(h % 3)]; }
    int to(int h) const { return m_tris[static_cast<size_t>(h / 3)][static_cast<size_t>((h % 3 + 1) % 3)]; }
    static int next(int h) { return 3 * (h / 3) + (h % 3 + 1) % 3; }
    static int prev(int h) { return 3 * (h / 3) + (h % 3 + 2) % 3; }
    const gp_Pnt& node(int n) const { return m_nodes[static_cast<size_t>(n)]; }
    void checkTime() const {
        if (std::chrono::steady_clock::now() > m_deadline) {
            throw OutOfTime{};
        }
    }

    bool connect();
    void makeAtoms();
    bool smooth(int a, int b) const;
    double span(const Atom& atom, const Surface& s) const;
    std::optional<Surface> fitTo(Kind kind, const std::vector<int>& atoms, const Surface* start) const;
    bool fits(const Surface& s, const std::vector<int>& atoms) const;
    std::vector<int> grow(Surface& s, std::vector<int> members, const std::vector<bool>& taken) const;
    void curvedRegions();
    Handle(Geom_Surface) surfaceOf(const Surface& s, const std::vector<int>& triangles) const;
    TopoDS_Shape build();
};

// Joins each half-edge to its twin, turning triangles so that all face out of the body. False when
// the mesh is open, not one surface, or not orientable.
bool Recogniser::connect() {
    const size_t n = m_tris.size();
    std::unordered_map<std::uint64_t, std::vector<int>> edges; // by sorted node pair
    edges.reserve(n * 2);
    const auto key = [](int a, int b) {
        return (static_cast<std::uint64_t>(std::min(a, b)) << 32) |
               static_cast<std::uint32_t>(std::max(a, b));
    };
    for (size_t t = 0; t < n; ++t) {
        for (int k = 0; k < 3; ++k) {
            const int h = static_cast<int>(3 * t) + k;
            edges[key(from(h), to(h))].push_back(h);
        }
    }
    std::vector<int> mate(3 * n, -1);
    for (const auto& [k, hes] : edges) {
        if (hes.size() != 2) {
            return false; // open, or more than two triangles on an edge
        }
        mate[static_cast<size_t>(hes[0])] = hes[1];
        mate[static_cast<size_t>(hes[1])] = hes[0];
    }
    // Turn triangles so that each edge is run both ways.
    std::vector<int> flip(n, -1);
    for (size_t start = 0; start < n; ++start) {
        if (flip[start] >= 0) {
            continue;
        }
        flip[start] = 0;
        std::vector<size_t> stack{start};
        while (!stack.empty()) {
            const size_t t = stack.back();
            stack.pop_back();
            for (int k = 0; k < 3; ++k) {
                const int h = static_cast<int>(3 * t) + k;
                const int m = mate[static_cast<size_t>(h)];
                const size_t u = static_cast<size_t>(m / 3);
                const int want = flip[t] ^ (from(h) == from(m) ? 1 : 0); // run the same way: one turns
                if (flip[u] < 0) {
                    flip[u] = want;
                    stack.push_back(u);
                } else if (flip[u] != want) {
                    return false; // not orientable
                }
            }
        }
    }
    double volume = 0;
    for (size_t t = 0; t < n; ++t) {
        if (flip[t]) {
            std::swap(m_tris[t][1], m_tris[t][2]);
        }
        volume += node(m_tris[t][0]).XYZ().Dot(node(m_tris[t][1]).XYZ().Crossed(node(m_tris[t][2]).XYZ()));
    }
    if (volume < 0) {
        for (auto& t : m_tris) {
            std::swap(t[1], t[2]);
        }
    }
    std::unordered_map<std::uint64_t, int> directed;
    directed.reserve(n * 3);
    const auto run = [](int a, int b) {
        return (static_cast<std::uint64_t>(a) << 32) | static_cast<std::uint32_t>(b);
    };
    for (int h = 0; h < static_cast<int>(3 * n); ++h) {
        directed[run(from(h), to(h))] = h;
    }
    m_twin.assign(3 * n, -1);
    for (int h = 0; h < static_cast<int>(3 * n); ++h) {
        const auto it = directed.find(run(to(h), from(h)));
        if (it == directed.end()) {
            return false;
        }
        m_twin[static_cast<size_t>(h)] = it->second;
    }
    // One fan of triangles round each corner (two cones touching at a point are not one surface).
    std::vector<int> outgoing(m_nodes.size(), 0), anyOut(m_nodes.size(), -1);
    for (int h = 0; h < static_cast<int>(3 * n); ++h) {
        ++outgoing[static_cast<size_t>(from(h))];
        anyOut[static_cast<size_t>(from(h))] = h;
    }
    for (size_t v = 0; v < m_nodes.size(); ++v) {
        if (anyOut[v] < 0) {
            continue;
        }
        int count = 0;
        int h = anyOut[v];
        do {
            h = m_twin[static_cast<size_t>(prev(h))];
            ++count;
        } while (h != anyOut[v] && count <= outgoing[v]);
        if (count != outgoing[v]) {
            return false;
        }
    }
    m_normal.resize(n);
    m_area.resize(n);
    for (size_t t = 0; t < n; ++t) {
        const gp_XYZ a = node(m_tris[t][0]).XYZ();
        const gp_XYZ c = (node(m_tris[t][1]).XYZ() - a).Crossed(node(m_tris[t][2]).XYZ() - a);
        m_area[t] = c.Modulus() / 2;
        if (!(m_area[t] > 0)) {
            return false;
        }
        m_normal[t] = c / (2 * m_area[t]);
    }
    return true;
}

// Triangles in one plane, grown from the largest: all their corners within the plane tolerance.
void Recogniser::makeAtoms() {
    const int n = static_cast<int>(m_tris.size());
    std::vector<int> order(static_cast<size_t>(n));
    for (int t = 0; t < n; ++t) {
        order[static_cast<size_t>(t)] = t;
    }
    std::sort(order.begin(), order.end(),
              [&](int a, int b) { return m_area[static_cast<size_t>(a)] > m_area[static_cast<size_t>(b)]; });
    m_atomOf.assign(static_cast<size_t>(n), -1);
    for (const int seed : order) {
        if (m_atomOf[static_cast<size_t>(seed)] >= 0) {
            continue;
        }
        const int id = static_cast<int>(m_atoms.size());
        const gp_XYZ n0 = m_normal[static_cast<size_t>(seed)];
        const gp_XYZ p0 = node(m_tris[static_cast<size_t>(seed)][0]).XYZ();
        Atom atom;
        atom.triangles = {seed};
        m_atomOf[static_cast<size_t>(seed)] = id;
        for (size_t i = 0; i < atom.triangles.size(); ++i) {
            const int t = atom.triangles[i];
            for (int k = 0; k < 3; ++k) {
                const int u = m_twin[static_cast<size_t>(3 * t + k)] / 3;
                if (m_atomOf[static_cast<size_t>(u)] >= 0 || m_normal[static_cast<size_t>(u)].Dot(n0) <= 0) {
                    continue;
                }
                bool inPlane = true;
                for (const int c : m_tris[static_cast<size_t>(u)]) {
                    inPlane = inPlane && std::abs((node(c).XYZ() - p0).Dot(n0)) <= m_planeTol;
                }
                if (inPlane) {
                    m_atomOf[static_cast<size_t>(u)] = id;
                    atom.triangles.push_back(u);
                }
            }
        }
        gp_XYZ normal(0, 0, 0), centre(0, 0, 0);
        std::set<int> corners;
        for (const int t : atom.triangles) {
            const auto& tri = m_tris[static_cast<size_t>(t)];
            const double a = m_area[static_cast<size_t>(t)];
            normal += m_normal[static_cast<size_t>(t)] * a;
            centre += (node(tri[0]).XYZ() + node(tri[1]).XYZ() + node(tri[2]).XYZ()) * (a / 3);
            atom.area += a;
            corners.insert(tri.begin(), tri.end());
        }
        atom.plane = gp_Pln(gp_Pnt(centre / atom.area), gp_Dir(normal));
        atom.corners.assign(corners.begin(), corners.end());
        m_atoms.push_back(std::move(atom));
    }
    for (int h = 0; h < static_cast<int>(m_twin.size()); ++h) {
        const int a = m_atomOf[static_cast<size_t>(h / 3)];
        const int b = m_atomOf[static_cast<size_t>(m_twin[static_cast<size_t>(h)] / 3)];
        if (a != b) {
            m_atoms[static_cast<size_t>(a)].sides[b].push_back(h);
        }
    }
}

// Whether two neighbouring atoms bend into each other gently enough to be facets of one curved face.
bool Recogniser::smooth(int a, int b) const {
    const double angle = m_atoms[static_cast<size_t>(a)].plane.Axis().Direction().Angle(
        m_atoms[static_cast<size_t>(b)].plane.Axis().Direction());
    return angle >= kMinFacetAngle && angle <= kMaxFacetAngle;
}

// How far round the surface's axis (or centre) an atom reaches, in radians.
double Recogniser::span(const Atom& atom, const Surface& s) const {
    const gp_XYZ o = s.axes.Location().XYZ();
    const gp_XYZ d = s.axes.Direction().XYZ();
    std::vector<gp_XYZ> dirs;
    gp_XYZ mean(0, 0, 0);
    for (const int c : atom.corners) {
        gp_XYZ w = node(c).XYZ() - o;
        if (s.kind != Kind::Sphere) {
            w -= d * w.Dot(d);
        }
        if (w.Modulus() > 0) {
            dirs.push_back(w.Normalized());
            mean += dirs.back();
        }
    }
    if (dirs.empty() || mean.Modulus() <= 0) {
        return kPi;
    }
    mean.Normalize();
    if (s.kind == Kind::Sphere) {
        double most = 0;
        for (const gp_XYZ& w : dirs) {
            most = std::max(most, std::acos(std::clamp(w.Dot(mean), -1.0, 1.0)));
        }
        return 2 * most;
    }
    const gp_XYZ side = d.Crossed(mean);
    double lo = 0, hi = 0;
    for (const gp_XYZ& w : dirs) {
        const double a = std::atan2(w.Dot(side), w.Dot(mean));
        lo = std::min(lo, a);
        hi = std::max(hi, a);
    }
    return hi - lo;
}

std::optional<Surface> Recogniser::fitTo(Kind kind, const std::vector<int>& atoms,
                                         const Surface* start) const {
    std::set<int> corners;
    std::vector<gp_XYZ> normals, centres;
    std::vector<double> areas;
    for (const int a : atoms) {
        const Atom& atom = m_atoms[static_cast<size_t>(a)];
        corners.insert(atom.corners.begin(), atom.corners.end());
        for (const int t : atom.triangles) {
            const auto& tri = m_tris[static_cast<size_t>(t)];
            normals.push_back(m_normal[static_cast<size_t>(t)]);
            areas.push_back(m_area[static_cast<size_t>(t)]);
            centres.push_back((node(tri[0]).XYZ() + node(tri[1]).XYZ() + node(tri[2]).XYZ()) / 3);
        }
    }
    // Work about the middle of the points, for better rounding.
    gp_XYZ middle(0, 0, 0);
    for (const int c : corners) {
        middle += node(c).XYZ();
    }
    middle /= static_cast<double>(corners.size());
    std::vector<gp_XYZ> points;
    for (const int c : corners) {
        points.push_back(node(c).XYZ() - middle);
    }
    for (gp_XYZ& c : centres) {
        c -= middle;
    }
    std::optional<Surface> from;
    if (start) {
        from = moved(*start, middle.Reversed());
    }
    std::optional<Surface> s;
    switch (kind) {
    case Kind::Cylinder:
        s = fitCylinder(points, normals, areas, from ? &*from : nullptr);
        break;
    case Kind::Cone:
        s = fitCone(points, normals, areas, centres, from ? &*from : nullptr);
        break;
    case Kind::Sphere:
        s = fitSphere(points, from ? &*from : nullptr);
        break;
    case Kind::Plane:
        break;
    }
    if (!s || (s->kind != Kind::Cone && s->radius > 100 * m_size)) {
        return std::nullopt;
    }
    if (s->kind == Kind::Cone && s->axes.Location().XYZ().Modulus() > 100 * m_size) {
        return std::nullopt;
    }
    return moved(*s, middle);
}

bool Recogniser::fits(const Surface& s, const std::vector<int>& atoms) const {
    for (const int a : atoms) {
        for (const int c : m_atoms[static_cast<size_t>(a)].corners) {
            if (distanceTo(s, node(c).XYZ()) > m_fitTol) {
                return false;
            }
        }
    }
    return true;
}

// The atoms next to `members` that lie on `s` too, refitting it as it grows.
std::vector<int> Recogniser::grow(Surface& s, std::vector<int> members,
                                  const std::vector<bool>& taken) const {
    std::set<int> in(members.begin(), members.end());
    std::vector<int> queue = members;
    size_t lastFit = members.size();
    for (size_t i = 0; i < queue.size(); ++i) {
        checkTime();
        const int a = queue[i];
        for (const auto& [b, hes] : m_atoms[static_cast<size_t>(a)].sides) {
            if (taken[static_cast<size_t>(b)] || in.count(b) || !smooth(a, b)) {
                continue;
            }
            const Atom& atom = m_atoms[static_cast<size_t>(b)];
            if (!fits(s, {b}) || span(atom, s) > kMaxFacetAngle * 1.25) {
                continue;
            }
            in.insert(b);
            members.push_back(b);
            queue.push_back(b);
            if (members.size() >= lastFit * 3 / 2 + 2) {
                if (const std::optional<Surface> better = fitTo(s.kind, members, &s);
                    better && fits(*better, members)) {
                    s = *better;
                }
                lastFit = members.size();
            }
        }
    }
    if (const std::optional<Surface> better = fitTo(s.kind, members, &s); better && fits(*better, members)) {
        s = *better;
    }
    return members;
}

// Curved faces: atoms that bend gently into each other and whose corners all lie on one cylinder,
// cone or sphere.
void Recogniser::curvedRegions() {
    std::vector<bool> taken(m_atoms.size(), false);
    for (size_t seed = 0; seed < m_atoms.size(); ++seed) {
        checkTime();
        if (taken[seed]) {
            continue;
        }
        // A small neighbourhood of atoms of about the same size, bending gently.
        const double area = m_atoms[seed].area;
        std::vector<int> hood{static_cast<int>(seed)};
        std::set<int> corners(m_atoms[seed].corners.begin(), m_atoms[seed].corners.end());
        for (size_t i = 0; i < hood.size() && hood.size() < 12; ++i) {
            for (const auto& [b, hes] : m_atoms[static_cast<size_t>(hood[i])].sides) {
                const double other = m_atoms[static_cast<size_t>(b)].area;
                if (taken[static_cast<size_t>(b)] || std::find(hood.begin(), hood.end(), b) != hood.end() ||
                    !smooth(hood[i], b) || other > 6 * area || area > 6 * other) {
                    continue;
                }
                hood.push_back(b);
                corners.insert(m_atoms[static_cast<size_t>(b)].corners.begin(),
                               m_atoms[static_cast<size_t>(b)].corners.end());
                if (hood.size() >= 12) {
                    break;
                }
            }
        }
        if (hood.size() < 3 || corners.size() < 8) {
            continue;
        }
        std::optional<Surface> best;
        std::vector<int> bestMembers;
        size_t bestTriangles = 0;
        for (const Kind kind : {Kind::Cylinder, Kind::Cone, Kind::Sphere}) {
            std::optional<Surface> s = fitTo(kind, hood, nullptr);
            if (!s || !fits(*s, hood)) {
                continue;
            }
            std::vector<int> members = grow(*s, hood, taken);
            if (!fits(*s, members)) {
                continue;
            }
            // Facets of one curved face are about the same size round it: a much wider one is a
            // flat face that happens to have its corners on the surface.
            std::vector<double> spans;
            size_t triangles = 0;
            for (const int m : members) {
                spans.push_back(span(m_atoms[static_cast<size_t>(m)], *s));
                triangles += m_atoms[static_cast<size_t>(m)].triangles.size();
            }
            std::sort(spans.begin(), spans.end());
            if (spans.back() > 4 * spans[spans.size() / 2] || spans.back() > kMaxFacetAngle * 1.25) {
                continue;
            }
            if (triangles > bestTriangles) {
                best = s;
                bestMembers = std::move(members);
                bestTriangles = triangles;
            }
        }
        if (!best) {
            continue;
        }
        Region r;
        r.surface = *best;
        for (const int m : bestMembers) {
            taken[static_cast<size_t>(m)] = true;
            const auto& tris = m_atoms[static_cast<size_t>(m)].triangles;
            r.triangles.insert(r.triangles.end(), tris.begin(), tris.end());
        }
        m_regions.push_back(std::move(r));
    }
    for (size_t a = 0; a < m_atoms.size(); ++a) {
        if (!taken[a]) {
            Region r;
            r.surface.plane = m_atoms[a].plane;
            r.triangles = m_atoms[a].triangles;
            m_regions.push_back(std::move(r));
        }
    }
}

Handle(Geom_Surface) Recogniser::surfaceOf(const Surface& s, const std::vector<int>& triangles) const {
    switch (s.kind) {
    case Kind::Plane:
        return new Geom_Plane(s.plane);
    case Kind::Cylinder:
        return new Geom_CylindricalSurface(s.axes, s.radius);
    case Kind::Sphere:
        return new Geom_SphericalSurface(s.axes, s.radius);
    case Kind::Cone: {
        // Placed as far along the axis as the face reaches, so that its radius there is not zero.
        double h = 0;
        for (const int t : triangles) {
            for (const int c : m_tris[static_cast<size_t>(t)]) {
                h = std::max(h, (node(c).XYZ() - s.axes.Location().XYZ()).Dot(s.axes.Direction().XYZ()));
            }
        }
        gp_Ax3 at = s.axes;
        at.SetLocation(gp_Pnt(s.axes.Location().XYZ() + s.axes.Direction().XYZ() * h));
        return new Geom_ConicalSurface(at, s.angle, h * std::tan(s.angle));
    }
    }
    return {};
}

TopoDS_Shape Recogniser::run() {
    if (!connect()) {
        return {};
    }
    gp_XYZ lo(1e300, 1e300, 1e300), hi(-1e300, -1e300, -1e300);
    for (const auto& t : m_tris) {
        for (const int c : t) {
            for (int i = 1; i <= 3; ++i) {
                lo.SetCoord(i, std::min(lo.Coord(i), node(c).Coord(i)));
                hi.SetCoord(i, std::max(hi.Coord(i), node(c).Coord(i)));
            }
        }
    }
    m_size = (hi - lo).Modulus();
    if (!(m_size > 0)) {
        return {};
    }
    m_planeTol = 2e-6 * m_size;
    m_fitTol = 1e-5 * m_size;
    try {
        makeAtoms();
        curvedRegions();
        m_region.assign(m_tris.size(), -1);
        for (size_t r = 0; r < m_regions.size(); ++r) {
            for (const int t : m_regions[r].triangles) {
                m_region[static_cast<size_t>(t)] = static_cast<int>(r);
            }
        }
        if (m_regions.size() == m_atoms.size()) {
            return {}; // nothing curved found: the facets as they are
        }
        return build();
    } catch (const OutOfTime&) {
        return {};
    } catch (const Standard_Failure&) {
        return {};
    }
}

// The faces of the regions, joined by the edges where their surfaces meet.
TopoDS_Shape Recogniser::build() {
    BRep_Builder builder;
    std::vector<Handle(Geom_Surface)> surfaces;
    for (Region& r : m_regions) {
        Surface& s = r.surface;
        if (s.kind != Kind::Plane) {
            // The seam of the round surface opposite the middle of the face, so the face does not cross it.
            gp_XYZ sum(0, 0, 0);
            const gp_XYZ axis = s.axes.Direction().XYZ();
            for (const int t : r.triangles) {
                for (const int c : m_tris[static_cast<size_t>(t)]) {
                    gp_XYZ w = node(c).XYZ() - s.axes.Location().XYZ();
                    w -= axis * w.Dot(axis);
                    if (w.Modulus() > 0) {
                        sum += w.Normalized();
                    }
                }
            }
            sum -= axis * sum.Dot(axis);
            if (sum.Modulus() > 1e-6 * static_cast<double>(r.triangles.size())) {
                s.axes.SetXDirection(gp_Dir(sum.Reversed()));
            }
        }
        surfaces.push_back(surfaceOf(s, r.triangles));
    }

    const auto boundary = [&](int h) {
        return m_region[static_cast<size_t>(h / 3)] !=
               m_region[static_cast<size_t>(m_twin[static_cast<size_t>(h)] / 3)];
    };
    std::unordered_map<int, TopoDS_Vertex> vertices;
    const auto vertexAt = [&](int n) {
        auto found = vertices.find(n);
        if (found == vertices.end()) {
            TopoDS_Vertex v;
            builder.MakeVertex(v, node(n), Precision::Confusion());
            found = vertices.emplace(n, v).first;
        }
        return found->second;
    };
    const auto widen = [&](const TopoDS_Vertex& v, const gp_Pnt& p) {
        const double d = BRep_Tool::Pnt(v).Distance(p) * 1.05 + 1e-7;
        if (d > BRep_Tool::Tolerance(v)) {
            builder.UpdateVertex(v, d);
        }
    };
    const auto makeEdge = [&](const Handle(Geom_Curve) & c, double t0, double t1, const TopoDS_Vertex& v0,
                              const TopoDS_Vertex& v1) {
        TopoDS_Edge e;
        builder.MakeEdge(e, c, Precision::Confusion());
        TopoDS_Vertex a = v0, b = v1;
        a.Orientation(TopAbs_FORWARD);
        b.Orientation(TopAbs_REVERSED);
        builder.Add(e, a);
        builder.Add(e, b);
        builder.Range(e, t0, t1);
        widen(v0, c->Value(t0));
        widen(v1, c->Value(t1));
        return e;
    };
    const auto lineEdge = [&](int a, int b) {
        const gp_Pnt pa = node(a), pb = node(b);
        return makeEdge(new Geom_Line(pa, gp_Dir(gp_Vec(pa, pb))), 0.0, pa.Distance(pb), vertexAt(a),
                        vertexAt(b));
    };
    // Straight edges along a run of nodes, one per straight stretch.
    const auto polyline = [&](const std::vector<int>& run) {
        std::vector<TopoDS_Edge> edges;
        size_t start = 0;
        const size_t last = run.size() - 1;
        for (size_t i = 1; i <= last; ++i) {
            bool breakHere = i == last;
            if (!breakHere) {
                const gp_Pnt a = node(run[start]), b = node(run[i + 1]);
                const gp_Lin lin(a, gp_Dir(gp_Vec(a, b)));
                for (size_t k = start + 1; k <= i && !breakHere; ++k) {
                    breakHere = lin.Distance(node(run[k])) > m_planeTol;
                }
            }
            if (breakHere) {
                edges.push_back(lineEdge(run[start], run[i]));
                start = i;
            }
        }
        return edges;
    };
    const auto runLength = [&](const std::vector<int>& run) {
        double length = 0;
        for (size_t i = 1; i < run.size(); ++i) {
            length += node(run[i - 1]).Distance(node(run[i]));
        }
        return length;
    };
    // A circle through the run that lies on both surfaces (round a shared axis, or where a plane
    // cuts a round surface square to its axis).
    const auto circleAlong = [&](int ra, int rb, const std::vector<int>& run,
                                 bool closed) -> std::vector<TopoDS_Edge> {
        std::vector<gp_XYZ> points;
        gp_XYZ mean(0, 0, 0);
        for (size_t i = 0; i + (closed ? 1 : 0) < run.size(); ++i) {
            points.push_back(node(run[i]).XYZ());
            mean += points.back();
        }
        if (points.size() < 3) {
            return {};
        }
        mean /= static_cast<double>(points.size());
        const gp_XYZ normal = leastSpread(points, std::vector<double>(points.size(), 1.0), true);
        gp_XYZ e1, e2;
        across(normal, e1, e2);
        std::vector<gp_XY> flat;
        for (const gp_XYZ& p : points) {
            if (std::abs((p - mean).Dot(normal)) > m_fitTol) {
                return {};
            }
            flat.emplace_back((p - mean).Dot(e1), (p - mean).Dot(e2));
        }
        gp_XY c;
        double radius = 0;
        if (!fitCircle(flat, c, radius) || radius > 100 * m_size) {
            return {};
        }
        const gp_XYZ centre = mean + e1 * c.X() + e2 * c.Y();
        for (const gp_XYZ& p : points) {
            if (std::abs((p - centre).Modulus() - radius) > m_fitTol) {
                return {};
            }
        }
        // Turning the way the run goes, from its first node.
        gp_XYZ axis = normal;
        if ((points[0] - centre).Crossed(points[1] - centre).Dot(axis) < 0) {
            axis.Reverse();
        }
        const gp_Circ circle(gp_Ax2(gp_Pnt(centre), gp_Dir(axis), gp_Dir(points[0] - centre)), radius);
        double t1 = 2 * kPi;
        if (!closed) {
            t1 = ElCLib::Parameter(circle, node(run.back()));
            if (t1 <= 1e-9) {
                t1 += 2 * kPi;
            }
        }
        const double arc = radius * t1;
        const double chords = runLength(run);
        if (!(arc >= chords * 0.999 - m_fitTol && arc <= chords * 1.25 + m_fitTol)) {
            return {};
        }
        for (int i = 0; i <= 16; ++i) {
            const gp_XYZ p = ElCLib::Value(t1 * i / 16, circle).XYZ();
            for (const int r : {ra, rb}) {
                if (distanceTo(m_regions[static_cast<size_t>(r)].surface, p) > m_fitTol) {
                    return {};
                }
            }
        }
        const TopoDS_Vertex v0 = vertexAt(run.front());
        return {makeEdge(new Geom_Circle(circle), 0.0, t1, v0, closed ? v0 : vertexAt(run.back()))};
    };
    int intersections = 0;
    // The curve where two surfaces meet, along the run.
    const auto meetingCurve = [&](int ra, int rb, const std::vector<int>& run,
                                  bool closed) -> std::vector<TopoDS_Edge> {
        if (++intersections > kMaxIntersections) {
            return {};
        }
        GeomAPI_IntSS meet(surfaces[static_cast<size_t>(ra)], surfaces[static_cast<size_t>(rb)], m_fitTol);
        if (!meet.IsDone()) {
            return {};
        }
        const double chords = runLength(run);
        const double tol = 2 * m_fitTol;
        for (int i = 1; i <= meet.NbLines(); ++i) {
            Handle(Geom_Curve) c = meet.Line(i);
            GeomAPI_ProjectPointOnCurve project;
            std::vector<double> params;
            for (const int n : run) {
                project.Init(node(n), c);
                if (project.NbPoints() == 0 || project.LowerDistance() > tol) {
                    params.clear();
                    break;
                }
                params.push_back(project.LowerDistanceParameter());
            }
            if (params.empty()) {
                continue;
            }
            const bool periodic = c->IsPeriodic();
            const double period = periodic ? c->Period() : 0;
            const auto unwrap = [&](double t, double base) {
                while (periodic && t < base - 1e-12) {
                    t += period;
                }
                while (periodic && t >= base + period - 1e-12) {
                    t -= period;
                }
                return t;
            };
            double t0 = params.front(), t1 = params.back();
            bool forward = true;
            if (closed) {
                if (!periodic) {
                    continue;
                }
                forward = unwrap(params[1], t0) - t0 < period / 2;
                t1 = t0 + (forward ? period : -period);
            } else if (periodic) {
                const double end = unwrap(t1, t0);
                forward = unwrap(params[params.size() / 2], t0) <= end;
                t1 = forward ? end : end - period;
            } else {
                forward = t1 > t0;
            }
            if (!forward) {
                const double r0 = c->ReversedParameter(t0), r1 = c->ReversedParameter(t1);
                c = c->Reversed();
                t0 = r0;
                t1 = r1;
            }
            if (!(t1 > t0)) {
                continue;
            }
            const double length = GCPnts_AbscissaPoint::Length(GeomAdaptor_Curve(c), t0, t1);
            if (!(length >= chords * 0.999 - tol && length <= chords * 1.25 + tol)) {
                continue; // the long way round
            }
            const TopoDS_Vertex v0 = vertexAt(run.front());
            return {makeEdge(c, t0, t1, v0, closed ? v0 : vertexAt(run.back()))};
        }
        return {};
    };

    std::unordered_map<int, std::vector<TopoDS_Edge>> built; // by the smallest half-edge of the stretch
    std::vector<std::vector<std::vector<TopoDS_Edge>>> loops(m_regions.size());
    std::vector<bool> visited(m_twin.size(), false);
    for (int h0 = 0; h0 < static_cast<int>(m_twin.size()); ++h0) {
        if (visited[static_cast<size_t>(h0)] || !boundary(h0)) {
            continue;
        }
        checkTime();
        const int region = m_region[static_cast<size_t>(h0 / 3)];
        std::vector<int> loop;
        int h = h0;
        do {
            visited[static_cast<size_t>(h)] = true;
            loop.push_back(h);
            int g = next(h);
            int guard = 0;
            while (!boundary(g)) {
                g = next(m_twin[static_cast<size_t>(g)]);
                if (++guard > static_cast<int>(m_twin.size())) {
                    return {};
                }
            }
            h = g;
        } while (h != h0 && loop.size() <= m_twin.size());
        if (h != h0) {
            return {};
        }
        const auto acrossOf = [&](int he) {
            return m_region[static_cast<size_t>(m_twin[static_cast<size_t>(he)] / 3)];
        };
        // Start at a change of neighbour, so each stretch faces one region.
        size_t start = 0;
        bool changes = false;
        for (size_t i = 0; i < loop.size(); ++i) {
            if (acrossOf(loop[i]) != acrossOf(loop[(i + loop.size() - 1) % loop.size()])) {
                start = i;
                changes = true;
                break;
            }
        }
        std::rotate(loop.begin(), loop.begin() + static_cast<std::ptrdiff_t>(start), loop.end());
        std::vector<TopoDS_Edge> wire;
        for (size_t i = 0; i < loop.size();) {
            size_t j = i + 1;
            while (j < loop.size() && acrossOf(loop[j]) == acrossOf(loop[i])) {
                ++j;
            }
            const std::vector<int> stretch(loop.begin() + static_cast<std::ptrdiff_t>(i),
                                           loop.begin() + static_cast<std::ptrdiff_t>(j));
            i = j;
            int key = std::numeric_limits<int>::max();
            for (const int he : stretch) {
                key = std::min({key, he, m_twin[static_cast<size_t>(he)]});
            }
            const auto found = built.find(key);
            if (found != built.end()) {
                // Made from the other side: the same edges, the other way round.
                for (auto it = found->second.rbegin(); it != found->second.rend(); ++it) {
                    wire.push_back(TopoDS::Edge(it->Reversed()));
                }
                continue;
            }
            const int other = acrossOf(stretch.front());
            const bool closed = !changes;
            std::vector<int> run;
            for (const int he : stretch) {
                run.push_back(from(he));
            }
            run.push_back(closed ? from(stretch.front()) : to(stretch.back()));
            std::vector<TopoDS_Edge> edges;
            const Surface& sa = m_regions[static_cast<size_t>(region)].surface;
            const Surface& sb = m_regions[static_cast<size_t>(other)].surface;
            if (sa.kind != Kind::Plane || sb.kind != Kind::Plane) {
                // A straight stretch that lies on the round surfaces too (a line of a cylinder or a cone).
                bool line = !closed;
                if (line) {
                    const gp_Pnt a = node(run.front()), b = node(run.back());
                    const gp_Lin lin(a, gp_Dir(gp_Vec(a, b)));
                    for (const int n : run) {
                        line = line && lin.Distance(node(n)) <= m_planeTol;
                    }
                    const gp_XYZ mid = (a.XYZ() + b.XYZ()) / 2;
                    line = line && distanceTo(sa, mid) <= m_fitTol && distanceTo(sb, mid) <= m_fitTol;
                }
                if (line) {
                    edges = {lineEdge(run.front(), run.back())};
                } else if (run.size() >= 3) {
                    edges = circleAlong(region, other, run, closed);
                    if (edges.empty()) {
                        edges = meetingCurve(region, other, run, closed);
                    }
                }
            }
            if (edges.empty()) {
                edges = polyline(run);
            }
            // Each edge as far off its two faces' surfaces as it is, at most.
            for (const TopoDS_Edge& e : edges) {
                double f = 0, l = 0;
                const Handle(Geom_Curve) c = BRep_Tool::Curve(e, f, l);
                double off = 0;
                for (int k = 0; k <= 4; ++k) {
                    const gp_XYZ p = c->Value(f + (l - f) * k / 4).XYZ();
                    off = std::max({off, distanceTo(sa, p), distanceTo(sb, p)});
                }
                const double tol = off * 1.5 + 1e-7;
                if (tol > BRep_Tool::Tolerance(e)) {
                    builder.UpdateEdge(e, tol);
                    TopoDS_Vertex v0, v1;
                    TopExp::Vertices(e, v0, v1);
                    for (const TopoDS_Vertex& v : {v0, v1}) {
                        if (tol > BRep_Tool::Tolerance(v)) {
                            builder.UpdateVertex(v, tol);
                        }
                    }
                }
            }
            wire.insert(wire.end(), edges.begin(), edges.end());
            built.emplace(key, std::move(edges));
        }
        loops[static_cast<size_t>(region)].push_back(std::move(wire));
    }

    // Faces whose surface or edges are curved need curves on them, seams and checks; flat facets with
    // straight edges are as good as their triangles.
    std::vector<bool> curved(m_regions.size(), false);
    for (size_t r = 0; r < m_regions.size(); ++r) {
        curved[r] = m_regions[r].surface.kind != Kind::Plane;
        for (const std::vector<TopoDS_Edge>& edges : loops[r]) {
            for (const TopoDS_Edge& e : edges) {
                double f = 0, l = 0;
                const Handle(Geom_Curve) c = BRep_Tool::Curve(e, f, l);
                curved[r] = curved[r] || c.IsNull() || !c->IsKind(STANDARD_TYPE(Geom_Line));
            }
        }
    }
    std::vector<TopoDS_Face> faces(m_regions.size());
    for (size_t r = 0; r < m_regions.size(); ++r) {
        checkTime();
        const Region& region = m_regions[r];
        const Handle(Geom_Surface) & surface = surfaces[r];
        // Does the surface face out of the body here?
        const int t = region.triangles.front();
        const auto& tri = m_tris[static_cast<size_t>(t)];
        const gp_Pnt centre((node(tri[0]).XYZ() + node(tri[1]).XYZ() + node(tri[2]).XYZ()) / 3);
        double u = 0, v = 0;
        switch (region.surface.kind) {
        case Kind::Plane:
            ElSLib::Parameters(region.surface.plane, centre, u, v);
            break;
        case Kind::Cylinder:
            ElSLib::Parameters(Handle(Geom_CylindricalSurface)::DownCast(surface)->Cylinder(), centre, u, v);
            break;
        case Kind::Cone:
            ElSLib::Parameters(Handle(Geom_ConicalSurface)::DownCast(surface)->Cone(), centre, u, v);
            break;
        case Kind::Sphere:
            ElSLib::Parameters(Handle(Geom_SphericalSurface)::DownCast(surface)->Sphere(), centre, u, v);
            break;
        }
        gp_Pnt p;
        gp_Vec du, dv;
        surface->D1(u, v, p, du, dv);
        const bool flip = du.Crossed(dv).XYZ().Dot(m_normal[static_cast<size_t>(t)]) < 0;
        TopoDS_Face face;
        if (loops[r].empty()) {
            BRepBuilderAPI_MakeFace whole(surface, Precision::Confusion()); // a whole ball
            if (!whole.IsDone()) {
                return {};
            }
            face = whole.Face();
        } else {
            builder.MakeFace(face, surface, Precision::Confusion());
            for (const std::vector<TopoDS_Edge>& edges : loops[r]) {
                TopoDS_Wire wire;
                builder.MakeWire(wire);
                if (flip) {
                    for (auto it = edges.rbegin(); it != edges.rend(); ++it) {
                        builder.Add(wire, it->Reversed());
                    }
                } else {
                    for (const TopoDS_Edge& e : edges) {
                        builder.Add(wire, e);
                    }
                }
                wire.Closed(true);
                builder.Add(face, wire);
            }
        }
        if (flip) {
            face.Reverse();
        }
        faces[r] = face;
    }
    // Curves on the round faces and their seams, with one record of what changed, so that an edge
    // one face changes is changed in its neighbour too.
    Handle(ShapeBuild_ReShape) context = new ShapeBuild_ReShape();
    std::vector<TopoDS_Shape> made(faces.begin(), faces.end());
    for (size_t r = 0; r < m_regions.size(); ++r) {
        if (m_regions[r].surface.kind == Kind::Plane) {
            continue;
        }
        checkTime();
        ShapeFix_Face fix;
        fix.SetContext(context);
        fix.Init(faces[r]);
        fix.Perform();
        made[r] = fix.Result();
    }
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    for (const TopoDS_Shape& m : made) {
        for (TopExp_Explorer it(m, TopAbs_FACE); it.More(); it.Next()) {
            builder.Add(shell, it.Current());
        }
    }
    const TopoDS_Shape fixed = context->Apply(shell);
    if (fixed.ShapeType() != TopAbs_SHELL) {
        return {};
    }
    shell = TopoDS::Shell(fixed);
    // Edges of curved faces: their curves on the faces matched to their 3D curves.
    {
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
        for (size_t r = 0; r < m_regions.size(); ++r) {
            if (curved[r]) {
                TopExp::MapShapes(context->Apply(made[r]), TopAbs_EDGE, edges);
            }
        }
        ShapeFix_Edge fixEdge;
        for (int i = 1; i <= edges.Extent(); ++i) {
            const TopoDS_Edge& e = TopoDS::Edge(edges(i));
            if (!BRep_Tool::SameParameter(e) || !BRep_Tool::SameRange(e)) {
                fixEdge.FixSameParameter(e);
            }
        }
    }
    shell.Closed(BRep_Tool::IsClosed(shell));
    if (!shell.Closed()) {
        return {};
    }
    // The curved faces are sound, and the body holds as much as the mesh, give or take the facets'
    // sag (straight facets count as their triangles).
    double meshVolume = 0, volume = 0;
    for (size_t r = 0; r < m_regions.size(); ++r) {
        for (const int t : m_regions[r].triangles) {
            const auto& tri = m_tris[static_cast<size_t>(t)];
            const double v = node(tri[0]).XYZ().Dot(node(tri[1]).XYZ().Crossed(node(tri[2]).XYZ())) / 6;
            meshVolume += v;
            volume += curved[r] ? 0.0 : v;
        }
        if (!curved[r]) {
            continue;
        }
        checkTime();
        const TopoDS_Shape now = context->Apply(made[r]);
        for (TopExp_Explorer it(now, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face& face = TopoDS::Face(it.Current());
            if (!BRepCheck_Analyzer(face).IsValid()) {
                return {};
            }
            // About the origin, as the triangles are.
            BRepGProp_Face surface(face);
            BRepGProp_Domain domain(face);
            volume += BRepGProp_Vinert(surface, domain, gp::Origin()).Mass();
        }
    }
    if (!(volume > 0) || !(std::abs(volume - meshVolume) <= 0.1 * meshVolume)) {
        return {};
    }
    return shell;
}

} // namespace

TopoDS_Shape recognisedShell(const std::vector<gp_Pnt>& nodes,
                             const std::vector<std::array<int, 3>>& triangles) {
    if (triangles.size() < 4 || triangles.size() > kMaxRecognisedTriangles) {
        return {};
    }
    try {
        return Recogniser(nodes, triangles).run();
    } catch (const Standard_Failure&) {
        return {};
    }
}

} // namespace bl::kernel
