#include "doc/PointCloud.h"

#include "doc/PartModel.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <Eigen/SVD>
#include <Eigen/LU>
#include <QObject>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::doc {
namespace {

using Vec = Eigen::Vector3d;
using Matrix = Eigen::Matrix3d;

Vec vector(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
gp_Pnt point(const Vec& v) { return {v.x(), v.y(), v.z()}; }

struct Move {
    Matrix rotation = Matrix::Identity();
    Vec offset = Vec::Zero();

    gp_Pnt apply(const gp_Pnt& p) const { return point(rotation * vector(p) + offset); }
};

// Least-squares rigid motion, rejecting collinear picks and reflections.
Move fit(const PointPairs& pairs) {
    Vec a = Vec::Zero(), b = Vec::Zero();
    for (const auto& [p, q] : pairs) {
        a += vector(p);
        b += vector(q);
    }
    a /= double(pairs.size());
    b /= double(pairs.size());
    Matrix h = Matrix::Zero();
    for (const auto& [p, q] : pairs) {
        h += (vector(p) - a) * (vector(q) - b).transpose();
    }
    Eigen::JacobiSVD<Matrix> svd(h, Eigen::ComputeFullU | Eigen::ComputeFullV);
    if (svd.rank() < 2) {
        throw std::runtime_error(QObject::tr("Pick at least three pairs away from a single line.").toStdString());
    }
    Matrix v = svd.matrixV();
    if (v.determinant() * svd.matrixU().determinant() < 0) v.col(2) *= -1;
    const Matrix r = v * svd.matrixU().transpose();
    return {r, b - r * a};
}

// Scans of prismatic parts often have thousands of points per rectangular face.
// Clamp in plane coordinates only when the four straight edges follow the UV axes.
struct Target {
    TopoDS_Face face;
    Bnd_Box box;
    std::optional<gp_Ax3> axes;
    double u0{}, u1{}, v0{}, v1{};

    explicit Target(const TopoDS_Face& f) : face(f) {
        BRepBndLib::Add(f, box, false);
        BRepAdaptor_Surface surface(f);
        if (surface.GetType() != GeomAbs_Plane) return;
        const auto frame = surface.Plane().Position();
        int count = 0;
        for (TopExp_Explorer it(f, TopAbs_EDGE); it.More(); it.Next()) {
            BRepAdaptor_Curve edge(TopoDS::Edge(it.Current()));
            if (edge.GetType() != GeomAbs_Line) return;
            const auto dir = edge.Line().Direction();
            if (!dir.IsParallel(frame.XDirection(), 1e-12) &&
                !dir.IsParallel(frame.YDirection(), 1e-12)) return;
            ++count;
        }
        if (count == 4) {
            axes = frame;
            BRepTools::UVBounds(face, u0, u1, v0, v1);
        }
    }

    gp_Pnt nearest(const gp_Pnt& p) const {
        if (axes) {
            const gp_Vec d(axes->Location(), p);
            const gp_Vec x(axes->XDirection()), y(axes->YDirection());
            return axes->Location().Translated(x * std::clamp(d.Dot(x), u0, u1) +
                                               y * std::clamp(d.Dot(y), v0, v1));
        }
        BRepExtrema_DistShapeShape distance(BRepBuilderAPI_MakeVertex(p).Vertex(), face);
        if (!distance.IsDone()) {
            throw std::runtime_error(QObject::tr("Could not measure a face of the part.").toStdString());
        }
        return distance.PointOnShape2(1);
    }
};

struct Surface {
    std::vector<Target> faces;

    explicit Surface(const PartModel& model) {
        if (!model.scan || model.scan->points.empty()) {
            throw std::runtime_error(QObject::tr("Insert a point cloud first.").toStdString());
        }
        for (const auto& b : model.bodies) {
            if (!b.visible || b.shape.IsNull()) continue;
            for (TopExp_Explorer it(b.shape, TopAbs_FACE); it.More(); it.Next()) {
                faces.emplace_back(TopoDS::Face(it.Current()));
            }
        }
        if (faces.empty()) throw std::runtime_error(QObject::tr("Show a body with faces first.").toStdString());
    }

    gp_Pnt nearest(const gp_Pnt& p) const {
        gp_Pnt best;
        double distance = std::numeric_limits<double>::infinity();
        Bnd_Box box;
        box.Add(p);
        for (const auto& f : faces) {
            if (f.box.Distance(box) >= distance) continue;
            const auto q = f.nearest(p);
            if (const double d = p.Distance(q); d < distance) {
                best = q;
                distance = d;
            }
        }
        return best;
    }
};

} // namespace

Scan alignCloud(const PartModel& model, const PointPairs& pairs, int iterations) {
    if (iterations < 0 || iterations > 200 || (pairs.empty() && !iterations) ||
        (!pairs.empty() && pairs.size() < 3)) {
        throw std::runtime_error(QObject::tr("Use three or more pairs or refine with 1 to 200 iterations.")
                                     .toStdString());
    }
    const Surface surface(model);
    Move move = pairs.empty() ? Move{} : fit(pairs);
    PointPairs matches;
    const auto& samples = model.scan->points;
    for (int i = 0; i < iterations; ++i) {
        matches.clear();
        // Use an evenly spaced subset for the fit, then move and measure every sample.
        const size_t stride = (samples.size() + 9999) / 10000;
        double error = 0;
        for (size_t k = 0; k < samples.size(); k += stride) {
            const auto p = move.apply(samples[k].point);
            const auto q = surface.nearest(p);
            matches.emplace_back(p, q);
            error += p.SquareDistance(q);
        }
        if (error < 1e-16 * matches.size()) break;
        const auto step = fit(matches);
        move.offset = step.rotation * move.offset + step.offset;
        move.rotation = step.rotation * move.rotation;
        if (step.offset.norm() < 1e-9 && step.rotation.isApprox(Matrix::Identity(), 1e-10)) break;
    }
    auto result = std::make_shared<PointCloud>(*model.scan);
    for (auto& s : result->points) {
        s.point = move.apply(s.point);
        const Vec n = move.rotation * Vec(s.normal.X(), s.normal.Y(), s.normal.Z());
        s.normal.SetCoord(n.x(), n.y(), n.z());
    }
    return result;
}

Comparison compareCloud(const PartModel& model) {
    const Surface surface(model);
    Comparison c;
    c.distances.reserve(model.scan->points.size());
    for (const auto& s : model.scan->points) {
        const double d = surface.nearest(s.point).Distance(s.point);
        c.maximum = std::max(c.maximum, d);
        c.mean += d;
        c.rms += d * d;
        c.distances.push_back(d);
    }
    c.mean /= c.distances.size();
    c.rms = std::sqrt(c.rms / c.distances.size());
    return c;
}

} // namespace bl::doc
