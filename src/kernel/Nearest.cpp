#include "kernel/Nearest.h"

#include "kernel/Export.h"
#include "kernel/Mesher.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRep_Tool.hxx>
#include <ElSLib.hxx>
#include <OSD_Parallel.hxx>
#include <Poly_Triangulation.hxx>
#include <ShapeAnalysis_Surface.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace bl::kernel {

NearestPoint::NearestPoint(const std::vector<TopoDS_Shape>& shapes) {
    for (const TopoDS_Shape& shape : shapes) {
        if (shape.IsNull() || !TopExp_Explorer(shape, TopAbs_FACE).More()) {
            continue;
        }
        // A copy is meshed: looking must not change the mesh on show, nor the shapes an undo step holds.
        BRepBuilderAPI_Copy copy(shape, true, false);
        const double linear = meshTolerance(shape, MeshQuality::Fine).linear;
        triangulate(copy.Shape(), linear, 0.2, true);
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face face = TopoDS::Face(it.Current());
            TopLoc_Location location;
            const auto mesh = BRep_Tool::Triangulation(TopoDS::Face(copy.ModifiedShape(face)), location);
            if (mesh.IsNull() || !mesh->HasUVNodes()) {
                throw std::runtime_error("A face could not be sampled. Check the body.");
            }
            Face entry{face, BRepAdaptor_Surface(face, false).GetType() == GeomAbs_Plane ? 0.0 : linear, false};
            for (TopExp_Explorer edge(face, TopAbs_EDGE); edge.More() && !entry.curvedRim; edge.Next()) {
                const TopoDS_Edge& e = TopoDS::Edge(edge.Current());
                entry.curvedRim = !BRep_Tool::Degenerated(e) && BRepAdaptor_Curve(e).GetType() != GeomAbs_Line;
            }
            m_sag = std::max(m_sag, entry.curvedRim ? linear : entry.sag);
            const int index = static_cast<int>(m_faces.size());
            m_faces.push_back(entry);
            const gp_Trsf place = location.Transformation();
            std::map<std::pair<int, int>, int> sides; // how many triangles have it
            const size_t from = m_triangles.size();
            std::vector<std::array<int, 3>> nodes;
            for (int i = 1; i <= mesh->NbTriangles(); ++i) {
                std::array<int, 3> n{};
                mesh->Triangle(i).Get(n[0], n[1], n[2]);
                if (face.Orientation() == TopAbs_REVERSED) {
                    std::swap(n[1], n[2]);
                }
                Triangle t;
                t.face = index;
                for (size_t k = 0; k < 3; ++k) {
                    t.corners[k] = mesh->Node(n[k]).Transformed(place).XYZ();
                    t.uv[k] = mesh->UVNode(n[k]).XY();
                }
                t.normal = (t.corners[1] - t.corners[0]).Crossed(t.corners[2] - t.corners[0]);
                const double size = t.normal.Modulus();
                if (size < 1e-20) {
                    continue;
                }
                t.normal /= size;
                for (size_t k = 0; k < 3; ++k) {
                    ++sides[std::minmax(n[k], n[(k + 1) % 3])];
                }
                m_triangles.push_back(t);
                nodes.push_back(n);
            }
            for (size_t i = 0; i < nodes.size(); ++i) {
                for (size_t k = 0; k < 3; ++k) {
                    m_triangles[from + i].rim[k] = sides[std::minmax(nodes[i][k], nodes[i][(k + 1) % 3])] == 1;
                }
            }
        }
    }
    if (m_triangles.empty()) {
        throw std::runtime_error("Choose a target body.");
    }
    m_nodes.reserve(m_triangles.size());
    build(0, static_cast<int>(m_triangles.size()));
}

int NearestPoint::build(int first, int count) {
    const int index = static_cast<int>(m_nodes.size());
    m_nodes.emplace_back();
    gp_XYZ low(1e300, 1e300, 1e300), high(-1e300, -1e300, -1e300);
    for (int i = first; i < first + count; ++i) {
        for (const gp_XYZ& c : m_triangles[static_cast<size_t>(i)].corners) {
            for (int k = 1; k <= 3; ++k) {
                low.SetCoord(k, std::min(low.Coord(k), c.Coord(k)));
                high.SetCoord(k, std::max(high.Coord(k), c.Coord(k)));
            }
        }
    }
    m_nodes[static_cast<size_t>(index)].low = low;
    m_nodes[static_cast<size_t>(index)].high = high;
    if (count <= 4) {
        m_nodes[static_cast<size_t>(index)].first = first;
        m_nodes[static_cast<size_t>(index)].count = count;
        return index;
    }
    const gp_XYZ size = high - low;
    const int axis = size.X() >= size.Y() && size.X() >= size.Z() ? 1 : size.Y() >= size.Z() ? 2 : 3;
    const auto middle = [axis](const Triangle& t) { return t.corners[0].Coord(axis) + t.corners[1].Coord(axis) + t.corners[2].Coord(axis); };
    const auto begin = m_triangles.begin() + first;
    const int half = count / 2;
    std::nth_element(begin, begin + half, begin + count, [&](const Triangle& a, const Triangle& b) { return middle(a) < middle(b); });
    build(first, half);
    const int right = build(first + half, count - half);
    m_nodes[static_cast<size_t>(index)].right = right;
    return index;
}

NearestPoint::OnMesh NearestPoint::onTriangle(int index, const gp_XYZ& p) const {
    const Triangle& t = m_triangles[static_cast<size_t>(index)];
    const auto& [a, b, c] = t.corners;
    const gp_XYZ ab = b - a, ac = c - a, ap = p - a;
    OnMesh best;
    best.triangle = index;
    // Inside, seen along the normal?
    const double d00 = ab.Dot(ab), d01 = ab.Dot(ac), d11 = ac.Dot(ac), d20 = ap.Dot(ab), d21 = ap.Dot(ac);
    const double det = d00 * d11 - d01 * d01;
    if (det > 0.0) {
        const double v = (d11 * d20 - d01 * d21) / det, w = (d00 * d21 - d01 * d20) / det, u = 1.0 - v - w;
        if (u >= 0.0 && v >= 0.0 && w >= 0.0) {
            best.weights = {u, v, w};
            best.point = a * u + b * v + c * w;
            best.distance = (p - best.point).Modulus();
            // Beside a curved outline the mesh and the face end at different places.
            for (size_t k = 0; k < 3 && !best.rim; ++k) {
                if (!t.rim[k]) {
                    continue;
                }
                const gp_XYZ side = t.corners[(k + 1) % 3] - t.corners[k];
                const double off = side.Crossed(best.point - t.corners[k]).Modulus() / std::max(side.Modulus(), 1e-300);
                best.rim = off <= (m_faces[static_cast<size_t>(t.face)].curvedRim ? 2.0 * m_sag : 1e-9);
            }
            return best;
        }
    }
    best.distance = std::numeric_limits<double>::infinity();
    for (size_t k = 0; k < 3; ++k) {
        const gp_XYZ& from = t.corners[k];
        const gp_XYZ side = t.corners[(k + 1) % 3] - from;
        const double length = side.SquareModulus();
        const double at = length > 0.0 ? std::clamp((p - from).Dot(side) / length, 0.0, 1.0) : 0.0;
        const gp_XYZ q = from + side * at;
        const double d = (p - q).Modulus();
        if (d < best.distance) {
            best.distance = d;
            best.point = q;
            best.weights = {};
            best.weights[k] = 1.0 - at;
            best.weights[(k + 1) % 3] = at;
            // A corner belongs to two sides; whether another triangle has the outline there is not known.
            best.rim = t.rim[k] || at <= 0.0 || at >= 1.0;
        }
    }
    return best;
}

NearestPoint::Hit NearestPoint::exact(const OnMesh& seen, const gp_Pnt& p) const {
    const Triangle& t = m_triangles[static_cast<size_t>(seen.triangle)];
    const Face& f = m_faces[static_cast<size_t>(t.face)];
    std::optional<gp_Pnt> foot;
    if (!seen.rim) {
        const BRepAdaptor_Surface surface(f.face, false);
        double u = 0.0, v = 0.0;
        try {
            switch (surface.GetType()) {
            case GeomAbs_Plane:
                ElSLib::Parameters(surface.Plane(), p, u, v);
                foot = surface.Value(u, v);
                break;
            case GeomAbs_Cylinder:
                ElSLib::Parameters(surface.Cylinder(), p, u, v);
                foot = surface.Value(u, v);
                break;
            case GeomAbs_Cone:
                ElSLib::Parameters(surface.Cone(), p, u, v);
                foot = surface.Value(u, v);
                break;
            case GeomAbs_Sphere:
                ElSLib::Parameters(surface.Sphere(), p, u, v);
                foot = surface.Value(u, v);
                break;
            case GeomAbs_Torus:
                ElSLib::Parameters(surface.Torus(), p, u, v);
                foot = surface.Value(u, v);
                break;
            default: {
                const gp_XY uv = t.uv[0] * seen.weights[0] + t.uv[1] * seen.weights[1] + t.uv[2] * seen.weights[2];
                ShapeAnalysis_Surface local(BRep_Tool::Surface(f.face));
                foot = local.Value(local.NextValueOfUV(gp_Pnt2d(uv), p, 1e-9));
            }
            }
        } catch (const Standard_Failure&) {
            foot.reset();
        }
        // It has to be the place the mesh showed, not one on the other side of a ring.
        if (foot && (foot->Distance(p) > seen.distance + 2.0 * m_sag + 1e-7 ||
                     foot->Distance(gp_Pnt(seen.point)) > 20.0 * m_sag + 0.3 * seen.distance + 1e-6)) {
            foot.reset();
        }
    }
    if (!foot) {
        BRepExtrema_DistShapeShape distance(BRepBuilderAPI_MakeVertex(p).Vertex(), f.face);
        if (!distance.IsDone() || distance.NbSolution() < 1) {
            throw std::runtime_error("Could not measure the distance to a face.");
        }
        foot = distance.PointOnShape2(1);
    }
    Hit hit{*foot, t.normal, foot->Distance(p), false};
    hit.inside = hit.distance > 1e-9 && gp_Vec(*foot, p).XYZ().Dot(t.normal) < 0.0;
    return hit;
}

NearestPoint::Hit NearestPoint::to(const gp_Pnt& p) const {
    const gp_XYZ at = p.XYZ();
    const auto off = [&at](const Node& n) {
        double sum = 0.0;
        for (int k = 1; k <= 3; ++k) {
            const double d = std::max({n.low.Coord(k) - at.Coord(k), at.Coord(k) - n.high.Coord(k), 0.0});
            sum += d * d;
        }
        return std::sqrt(sum);
    };
    double best = std::numeric_limits<double>::infinity();
    const double slack = 2.0 * m_sag + 1e-7; // the face behind the second nearest triangle can be the nearest
    std::vector<OnMesh> found;               // the best of each face
    std::vector<std::pair<double, int>> open{{off(m_nodes.front()), 0}};
    while (!open.empty()) {
        const auto [distance, index] = open.back();
        open.pop_back();
        if (distance > best + slack) {
            continue;
        }
        const Node& n = m_nodes[static_cast<size_t>(index)];
        if (n.count > 0) {
            for (int i = n.first; i < n.first + n.count; ++i) {
                const OnMesh here = onTriangle(i, at);
                if (here.distance > best + slack) {
                    continue;
                }
                best = std::min(best, here.distance);
                const int face = m_triangles[static_cast<size_t>(i)].face;
                const auto same = std::find_if(found.begin(), found.end(), [&](const OnMesh& o) { return m_triangles[static_cast<size_t>(o.triangle)].face == face; });
                if (same == found.end()) {
                    found.push_back(here);
                } else if (here.distance < same->distance - 1e-12 || (here.distance <= same->distance + 1e-12 && !here.rim)) {
                    *same = here;
                }
            }
            continue;
        }
        const int left = index + 1, right = n.right;
        const double toLeft = off(m_nodes[static_cast<size_t>(left)]), toRight = off(m_nodes[static_cast<size_t>(right)]);
        // The nearer one last, so that it is looked at first.
        if (toLeft < toRight) {
            open.emplace_back(toRight, right);
            open.emplace_back(toLeft, left);
        } else {
            open.emplace_back(toLeft, left);
            open.emplace_back(toRight, right);
        }
    }
    std::optional<Hit> nearest;
    double facing = -1.0;
    for (const OnMesh& here : found) {
        if (here.distance > best + slack) {
            continue;
        }
        const Hit hit = exact(here, p);
        // Beside an edge two faces are as near: the one that looks at the point most says which side it is on.
        const double looks = std::abs(gp_Vec(hit.point, p).XYZ().Dot(m_triangles[static_cast<size_t>(here.triangle)].normal));
        if (!nearest || hit.distance < nearest->distance - 1e-7 || (hit.distance < nearest->distance + 1e-7 && looks > facing)) {
            nearest = hit;
            facing = looks;
        }
    }
    // The mesh's normal is off by a few degrees; away from the outline the way to the point is exact.
    if (const gp_XYZ way = p.XYZ() - nearest->point.XYZ(); nearest->distance > 1e-6 && way.Dot(nearest->normal) * way.Dot(nearest->normal) > 0.9 * way.SquareModulus()) {
        nearest->normal = way / (nearest->inside ? -nearest->distance : nearest->distance);
    }
    return *nearest;
}

std::vector<NearestPoint::Hit> NearestPoint::to(const std::vector<gp_Pnt>& points) const {
    std::vector<Hit> hits(points.size());
    constexpr size_t kChunk = 256;
    std::mutex lock;
    std::exception_ptr failed;
    OSD_Parallel::For(0, static_cast<int>((points.size() + kChunk - 1) / kChunk), [&](int chunk) {
        const size_t from = static_cast<size_t>(chunk) * kChunk;
        try {
            for (size_t i = from; i < std::min(points.size(), from + kChunk); ++i) {
                hits[i] = to(points[i]);
            }
        } catch (...) {
            const std::scoped_lock hold(lock);
            failed = std::current_exception();
        }
    });
    if (failed) {
        std::rethrow_exception(failed);
    }
    return hits;
}

} // namespace bl::kernel
