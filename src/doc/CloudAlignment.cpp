#include "doc/PointCloud.h"

#include "doc/PartModel.h"

#include "kernel/Nearest.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>

#include <Eigen/Eigenvalues>
#include <Eigen/Geometry>
#include <Eigen/SVD>
#include <Eigen/LU>
#include <QObject>

#include <algorithm>
#include <cmath>
#include <limits>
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

// The small motion that brings the points nearest to the planes their nearest faces have there: they may
// slide along those, so a few steps do. What the planes leave open (along a rod, round a disc) stays.
struct Match {
    gp_Pnt from, to;
    gp_XYZ normal;
    double off = 0;
};
Move fitToPlanes(const std::vector<Match>& matches, double limit) {
    using Six = Eigen::Matrix<double, 6, 1>;
    Vec middle = Vec::Zero();
    size_t count = 0;
    for (const Match& m : matches) {
        if (m.off <= limit) {
            middle += vector(m.from);
            ++count;
        }
    }
    middle /= double(std::max<size_t>(count, 1));
    double size = 0;
    for (const Match& m : matches) {
        size = m.off <= limit ? std::max(size, (vector(m.from) - middle).norm()) : size;
    }
    size = std::max(size, 1e-9);
    Eigen::Matrix<double, 6, 6> a = Eigen::Matrix<double, 6, 6>::Zero();
    Six b = Six::Zero();
    for (const Match& m : matches) {
        if (m.off > limit) {
            continue;
        }
        const Vec n(m.normal.X(), m.normal.Y(), m.normal.Z());
        Six row;
        row << (vector(m.from) - middle).cross(n) / size, n; // turns times the size, so that both count alike
        a += row * row.transpose();
        b += row * n.dot(vector(m.to) - vector(m.from));
    }
    const Eigen::SelfAdjointEigenSolver<Eigen::Matrix<double, 6, 6>> eigen(a);
    Six x = Six::Zero();
    for (int k = 0; k < 6; ++k) {
        if (eigen.eigenvalues()[k] > 1e-4 * eigen.eigenvalues()[5]) {
            x += eigen.eigenvectors().col(k) * eigen.eigenvectors().col(k).dot(b) / eigen.eigenvalues()[k];
        }
    }
    const Vec turn = x.head<3>() / size;
    const double angle = turn.norm();
    const Matrix r = angle > 1e-15 ? Eigen::AngleAxisd(angle, turn / angle).toRotationMatrix() : Matrix(Matrix::Identity());
    return {r, middle + Vec(x.tail<3>()) - r * middle};
}

kernel::NearestPoint facesOf(const PartModel& model) {
    if (!model.scan || model.scan->points.empty()) {
        throw std::runtime_error(QObject::tr("Insert a point cloud first.").toStdString());
    }
    std::vector<TopoDS_Shape> shapes;
    for (const auto& b : model.bodies) {
        if (b.visible && !b.shape.IsNull() && TopExp_Explorer(b.shape, TopAbs_FACE).More()) {
            shapes.push_back(b.shape);
        }
    }
    if (shapes.empty()) throw std::runtime_error(QObject::tr("Show a body with faces first.").toStdString());
    return kernel::NearestPoint(shapes);
}

double sizeOfPart(const PartModel& model) {
    Bnd_Box box;
    for (const auto& b : model.bodies) {
        if (b.visible && !b.shape.IsNull()) {
            BRepBndLib::Add(b.shape, box, false);
        }
    }
    return box.IsVoid() ? 0.0 : std::sqrt(box.SquareExtent());
}

} // namespace

AlignedScan alignCloud(const PartModel& model, const PointPairs& pairs, int iterations) {
    if (iterations < 0 || iterations > 200 || (pairs.empty() && !iterations) ||
        (!pairs.empty() && pairs.size() < 3)) {
        throw std::runtime_error(QObject::tr("Use three or more pairs or refine with 1 to 200 iterations.")
                                     .toStdString());
    }
    const kernel::NearestPoint surface = facesOf(model);
    AlignedScan aligned;
    Move move = pairs.empty() ? Move{} : fit(pairs);
    const auto& samples = model.scan->points;
    const double part = sizeOfPart(model);
    // An evenly spaced part of a large scan is enough for the fit; the whole scan is moved.
    const size_t stride = (samples.size() + 9999) / 10000;
    std::vector<Match> matches;
    std::vector<double> sorted;
    double limit = std::numeric_limits<double>::infinity(); // points farther off do not belong to the part
    const auto look = [&](const Move& at) {
        std::vector<gp_Pnt> points;
        for (size_t k = 0; k < samples.size(); k += stride) {
            points.push_back(at.apply(samples[k].point));
        }
        const std::vector<kernel::NearestPoint::Hit> hits = surface.to(points);
        std::vector<Match> out;
        for (size_t k = 0; k < points.size(); ++k) {
            out.push_back({points[k], hits[k].point, hits[k].normal, hits[k].distance});
        }
        return out;
    };
    // Points of the table under the part and stray ones pull it off its place: once it lies about right,
    // those far beyond the common distance are left out.
    const auto strays = [&] {
        sorted.clear();
        for (const Match& m : matches) {
            sorted.push_back(m.off);
        }
        const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
        std::nth_element(sorted.begin(), middle, sorted.end());
        return std::max(4.0 * 1.4826 * *middle, 1e-4 * part);
    };
    const auto error = [&limit](const std::vector<Match>& all) {
        double sum = 0;
        size_t count = 0;
        for (const Match& m : all) {
            if (m.off <= limit) {
                sum += m.off * m.off;
                ++count;
            }
        }
        return count > 0 ? std::sqrt(sum / count) : std::numeric_limits<double>::infinity();
    };
    aligned.settled = iterations == 0;
    bool trimming = false;
    matches = look(move);
    double now = error(matches);
    for (int i = 0; i < iterations; ++i) {
        if (trimming) {
            limit = strays();
            now = error(matches);
        }
        const auto after = [&move](const Move& step) { return Move{step.rotation * move.rotation, step.rotation * move.offset + step.offset}; };
        Move next = after(fitToPlanes(matches, limit));
        std::vector<Match> there = look(next);
        if (error(there) > now) { // too far off for that: towards the nearest points
            PointPairs used;
            for (const Match& m : matches) {
                if (m.off <= limit) used.emplace_back(m.from, m.to);
            }
            Move step;
            try {
                step = fit(used);
            } catch (const std::runtime_error&) {
                if (!trimming) {
                    throw std::runtime_error(QObject::tr("The scan is so far off that all of it is nearest to one edge. Pick at least three pairs.")
                                                 .toStdString());
                }
                aligned.settled = true;
                break;
            }
            next = after(step);
            there = look(next);
        }
        ++aligned.iterations;
        const double then = error(there);
        const bool better = then < now;
        if (better) {
            move = next;
            matches = std::move(there);
        }
        // No nearer worth the name: with all points first, then without the strays.
        if (!better || then > 0.999 * now || then < 1e-9 * part) {
            if (trimming) {
                aligned.settled = true;
                break;
            }
            trimming = true;
        }
        now = std::min(then, now);
    }
    limit = iterations > 0 ? strays() : limit;
    size_t inliers = 0;
    for (const Match& m : matches) {
        const double d = m.off;
        if (d > limit) {
            ++aligned.outliers;
            continue;
        }
        ++inliers;
        aligned.maximum = std::max(aligned.maximum, d);
        aligned.mean += d;
        aligned.rms += d * d;
    }
    aligned.mean /= std::max<size_t>(inliers, 1);
    aligned.rms = std::sqrt(aligned.rms / std::max<size_t>(inliers, 1));
    // A scan that lies wrong still lies near the part somewhere: judge by the sizes of both.
    Bnd_Box scanned;
    for (const auto& s : samples) {
        scanned.Add(s.point);
    }
    const double scan = std::sqrt(scanned.SquareExtent());
    if (scan < 0.2 * part || scan > 5.0 * part) {
        aligned.doubt = QObject::tr("The scan is %1 mm across and the part %2 mm. Is the scan in other units?").arg(scan, 0, 'g', 3).arg(part, 0, 'g', 3);
    } else if (aligned.rms > 0.01 * part) {
        aligned.doubt = QObject::tr("The scan lies %1 mm off the part on average. Pick pairs of points to start from.").arg(aligned.rms, 0, 'g', 3);
    } else if (aligned.outliers > matches.size() / 5) {
        aligned.doubt = QObject::tr("%1 % of the points lie off the part and were left out. Check the result.").arg(100 * aligned.outliers / matches.size());
    }
    auto result = std::make_shared<PointCloud>(*model.scan);
    for (auto& s : result->points) {
        s.point = move.apply(s.point);
        const Vec n = move.rotation * Vec(s.normal.X(), s.normal.Y(), s.normal.Z());
        s.normal.SetCoord(n.x(), n.y(), n.z());
    }
    aligned.scan = std::move(result);
    return aligned;
}

Comparison compareCloud(const PartModel& model) {
    const kernel::NearestPoint surface = facesOf(model);
    Comparison c;
    c.distances.reserve(model.scan->points.size());
    std::vector<gp_Pnt> points;
    points.reserve(model.scan->points.size());
    for (const auto& s : model.scan->points) {
        points.push_back(s.point);
    }
    for (const auto& hit : surface.to(points)) {
        const double d = hit.distance;
        (hit.inside ? c.inside : c.outside) = std::max(hit.inside ? c.inside : c.outside, d);
        c.maximum = std::max(c.maximum, d);
        c.mean += d;
        c.rms += d * d;
        c.distances.push_back(hit.signedDistance());
    }
    c.mean /= c.distances.size();
    c.rms = std::sqrt(c.rms / c.distances.size());
    return c;
}

} // namespace bl::doc
