#include "kernel/Thumbnail.h"

#include "kernel/Export.h"
#include "kernel/Mesher.h"

#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Poly_PolygonOnTriangulation.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <NCollection_DataMap.hxx>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bl::kernel {
namespace {

struct Corner {
    double x, y, z; // right, up and towards the eye
    gp_Vec normal;  // in the same axes
};

struct Triangle {
    Corner corners[3];
    std::array<double, 3> color;
};

struct Line {
    gp_XYZ a, b;
};

// The picture's axes in model coordinates.
constexpr double kFill = 0.92; // of the picture's width, the model's

struct Axes {
    gp_XYZ right, up, eye;

    explicit Axes(const ViewDirection& view) {
        eye = view.eye.Modulus() > 0.0 ? view.eye.Normalized() : gp_XYZ(1, 1, 1).Normalized();
        right = view.up.Crossed(eye);
        if (right.Modulus() < 1e-9) { // up along the eye: any up will do
            right = (std::abs(eye.Y()) < 0.9 ? gp_XYZ(0, 1, 0) : gp_XYZ(0, 0, -1)).Crossed(eye);
        }
        right.Normalize();
        up = eye.Crossed(right);
    }
    gp_XYZ seen(const gp_XYZ& p) const { return {p.Dot(right), p.Dot(up), p.Dot(eye)}; }
};

// How fine a picture's triangles have to be.
struct Fineness {
    double linear, angle; // of the shape's size; radians
};

// The shapes' triangles, or those of a copy meshed for the picture where they have none that are as fine: made
// once for all the places a part is at.
class Meshes {
public:
    explicit Meshes(const Fineness& fineness) : m_fineness(fineness) {}

    TopoDS_Shape of(const TopoDS_Shape& shape) {
        const TopLoc_Location at = shape.Location();
        TopoDS_Shape own = shape.Located(TopLoc_Location());
        if (TopoDS_Shape* known = m_known.ChangeSeek(own)) {
            return known->IsNull() ? *known : known->Moved(at);
        }
        Bnd_Box box;
        BRepBndLib::Add(own, box);
        TopoDS_Shape meshed;
        if (!box.IsVoid()) {
            const double linear = std::max(1e-4, std::sqrt(box.SquareExtent()) * m_fineness.linear);
            meshed = own;
            if (!fineEnough(own, linear)) {
                meshed = detachedCopy(own); // not into the shape the model has
                triangulate(meshed, linear, m_fineness.angle);
            }
        }
        m_known.Bind(own, meshed);
        return meshed.IsNull() ? meshed : meshed.Moved(at);
    }

private:
    bool fineEnough(const TopoDS_Shape& shape, double linear) const {
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            TopLoc_Location location;
            const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), location);
            if (mesh.IsNull() || (m_fineness.angle < kIconFineness.angle && mesh->Deflection() > 1.5 * linear)) {
                return false;
            }
        }
        return true;
    }

public:
    static constexpr Fineness kIconFineness{0.004, 0.35};

private:
    Fineness m_fineness;
    NCollection_DataMap<TopoDS_Shape, TopoDS_Shape, TopTools_ShapeMapHasher> m_known;
};

void collect(const ThumbnailItem& item, const Axes& axes, Meshes& meshes, std::vector<Triangle>& triangles, std::vector<Line>& lines) {
    if (item.shape.IsNull()) {
        return;
    }
    NCollection_DataMap<TopoDS_Shape, int, TopTools_ShapeMapHasher> own;
    for (size_t i = 0; i < item.faces.size(); ++i) {
        own.Bind(item.faces[i].first, static_cast<int>(i));
    }
    std::vector<int> colors; // by face, in the order they are explored
    for (TopExp_Explorer it(item.shape, TopAbs_FACE); it.More(); it.Next()) {
        colors.push_back(own.IsBound(it.Current()) ? own.Find(it.Current()) : -1);
    }
    const TopoDS_Shape shape = meshes.of(item.shape);
    if (shape.IsNull()) {
        return;
    }
    size_t index = 0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next(), ++index) {
        const TopoDS_Face face = TopoDS::Face(it.Current());
        TopLoc_Location location;
        const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(face, location);
        if (mesh.IsNull()) {
            continue;
        }
        const gp_Trsf place = item.placement * location.Transformation();
        std::vector<gp_XYZ> nodes(static_cast<size_t>(mesh->NbNodes()) + 1);
        for (int i = 1; i <= mesh->NbNodes(); ++i) {
            nodes[static_cast<size_t>(i)] = axes.seen(mesh->Node(i).Transformed(place).XYZ());
        }
        std::vector<gp_XYZ> normals(nodes.size(), gp_XYZ(0, 0, 0)); // of the triangles round each node
        const int chosen = index < colors.size() ? colors[index] : -1;
        const std::array<double, 3>& color = chosen >= 0 ? item.faces[static_cast<size_t>(chosen)].second : item.color;
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            int n[3];
            mesh->Triangle(i).Get(n[0], n[1], n[2]);
            const gp_XYZ normal = (nodes[n[1]] - nodes[n[0]]).Crossed(nodes[n[2]] - nodes[n[0]]);
            for (const int k : n) {
                normals[static_cast<size_t>(k)] += normal;
            }
        }
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            int n[3];
            mesh->Triangle(i).Get(n[0], n[1], n[2]);
            Triangle t;
            t.color = color;
            for (int k = 0; k < 3; ++k) {
                const gp_XYZ& p = nodes[static_cast<size_t>(n[k])];
                t.corners[k] = {p.X(), p.Y(), p.Z(), gp_Vec(normals[static_cast<size_t>(n[k])])};
            }
            triangles.push_back(t);
        }
        for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
            const TopoDS_Edge edge = TopoDS::Edge(e.Current());
            if (BRep_Tool::IsClosed(edge, face)) {
                continue; // a seam
            }
            const Handle(Poly_PolygonOnTriangulation) polygon = BRep_Tool::PolygonOnTriangulation(edge, mesh, location);
            for (int i = 1; !polygon.IsNull() && i < polygon->NbNodes(); ++i) {
                lines.push_back({nodes[static_cast<size_t>(polygon->Node(i))], nodes[static_cast<size_t>(polygon->Node(i + 1))]});
            }
        }
    }
}

} // namespace

std::array<double, 2> thumbnailPoint(const gp_XYZ& p, int size, const ViewDirection& view, const ThumbnailFrame& frame) {
    const Axes axes(view);
    const gp_XYZ at = axes.seen(p), centre = axes.seen(frame.centre);
    const double scale = size * kFill / std::max(frame.extent, 1e-9);
    return {(at.X() - centre.X()) * scale + size / 2.0, size / 2.0 - (at.Y() - centre.Y()) * scale};
}

std::vector<std::uint8_t> drawThumbnail(const std::vector<ThumbnailItem>& items, int size, const ViewDirection& view,
                                        ThumbnailFrame* frame, bool keep) {
    const Axes axes(view);
    std::vector<Triangle> triangles;
    std::vector<Line> lines;
    // Round things look round in a large picture; an icon does not show the difference.
    Meshes meshes(size > 256 ? Fineness{0.4 / size, 0.12} : Meshes::kIconFineness);
    for (const ThumbnailItem& item : items) {
        collect(item, axes, meshes, triangles, lines);
    }
    double minX = std::numeric_limits<double>::max(), minY = minX, minZ = minX;
    double maxX = -minX, maxY = -minX, maxZ = -minX;
    for (const Triangle& t : triangles) {
        for (const Corner& c : t.corners) {
            minX = std::min(minX, c.x), maxX = std::max(maxX, c.x);
            minY = std::min(minY, c.y), maxY = std::max(maxY, c.y);
            minZ = std::min(minZ, c.z), maxZ = std::max(maxZ, c.z);
        }
    }
    double extent = std::max(maxX - minX, maxY - minY);
    if (triangles.empty() || size < 4 || !std::isfinite(extent) || extent < 1e-9) {
        return {};
    }
    double cx = (minX + maxX) / 2.0, cy = (minY + maxY) / 2.0;
    if (frame && keep && frame->extent > 0.0) {
        const gp_XYZ centre = axes.seen(frame->centre);
        cx = centre.X();
        cy = centre.Y();
        extent = frame->extent;
    } else if (frame) {
        frame->centre = axes.right * cx + axes.up * cy + axes.eye * ((minZ + maxZ) / 2.0);
        frame->extent = extent;
    }

    // Twice as large, and then made smaller: smooth edges.
    const int n = size * 2;
    const double scale = n * kFill / extent;
    const auto toX = [&](double x) { return (x - cx) * scale + n / 2.0; };
    const auto toY = [&](double y) { return n / 2.0 - (y - cy) * scale; };
    std::vector<float> depth(static_cast<size_t>(n) * n, -std::numeric_limits<float>::max());
    std::vector<float> rise(depth.size(), 0.0f); // how much deeper the face there gets from one pixel to the next
    std::vector<std::array<float, 3>> pixels(static_cast<size_t>(n) * n, {0.0f, 0.0f, 0.0f});
    const gp_XYZ light = gp_XYZ(-0.35, 0.55, 0.76).Normalized();

    for (const Triangle& t : triangles) {
        double x[3], y[3];
        for (int k = 0; k < 3; ++k) {
            x[k] = toX(t.corners[k].x);
            y[k] = toY(t.corners[k].y);
        }
        const double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (std::abs(area) < 1e-9) {
            continue;
        }
        float shade[3];
        for (int k = 0; k < 3; ++k) {
            gp_XYZ normal = t.corners[k].normal.XYZ();
            const double length = normal.Modulus();
            normal = length > 0.0 ? normal / length : gp_XYZ(0, 0, 1);
            if (normal.Z() < 0.0) { // towards the eye, whichever way the face is turned
                normal.Reverse();
            }
            shade[k] = static_cast<float>(0.42 + 0.62 * std::max(0.0, normal.Dot(light)));
        }
        const double z1 = t.corners[1].z - t.corners[0].z, z2 = t.corners[2].z - t.corners[0].z;
        const auto slope = static_cast<float>(std::abs(z1 * (y[2] - y[0]) - z2 * (y[1] - y[0])) / std::abs(area) +
                                              std::abs(z2 * (x[1] - x[0]) - z1 * (x[2] - x[0])) / std::abs(area));
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({x[0], x[1], x[2]}))));
        const int x1 = std::min(n - 1, static_cast<int>(std::ceil(std::max({x[0], x[1], x[2]}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({y[0], y[1], y[2]}))));
        const int y1 = std::min(n - 1, static_cast<int>(std::ceil(std::max({y[0], y[1], y[2]}))));
        for (int py = y0; py <= y1; ++py) {
            for (int px = x0; px <= x1; ++px) {
                const double sx = px + 0.5, sy = py + 0.5;
                const double b = ((sx - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (sy - y[0])) / area;
                const double c = ((x[1] - x[0]) * (sy - y[0]) - (sx - x[0]) * (y[1] - y[0])) / area;
                const double a = 1.0 - b - c;
                if (a < -1e-9 || b < -1e-9 || c < -1e-9) {
                    continue;
                }
                const auto z = static_cast<float>(a * t.corners[0].z + b * t.corners[1].z + c * t.corners[2].z);
                const size_t at = static_cast<size_t>(py) * n + px;
                if (z <= depth[at]) {
                    continue;
                }
                depth[at] = z;
                rise[at] = slope;
                const auto s = static_cast<float>(a * shade[0] + b * shade[1] + c * shade[2]);
                for (int k = 0; k < 3; ++k) {
                    pixels[at][k] = std::min(1.0f, static_cast<float>(t.color[k]) * s);
                }
            }
        }
    }

    // The edges, where nothing is in front of them but the faces they are on: those may come forward within
    // the pixel or two that a line is wide.
    const auto slack = static_cast<float>(0.75 / scale);
    for (const Line& line : lines) {
        const double ax = toX(line.a.X()), ay = toY(line.a.Y()), bx = toX(line.b.X()), by = toY(line.b.Y());
        const int steps = std::clamp(static_cast<int>(std::ceil(std::max(std::abs(bx - ax), std::abs(by - ay)))), 1, 4 * n);
        for (int i = 0; i <= steps; ++i) {
            const double f = static_cast<double>(i) / steps;
            const auto z = static_cast<float>(line.a.Z() + (line.b.Z() - line.a.Z()) * f);
            const int px = static_cast<int>(ax + (bx - ax) * f), py = static_cast<int>(ay + (by - ay) * f);
            for (const auto& [dx, dy] : {std::pair(0, 0), std::pair(1, 0), std::pair(0, 1)}) {
                const int qx = px + dx, qy = py + dy;
                if (qx < 0 || qy < 0 || qx >= n || qy >= n) {
                    continue;
                }
                const size_t at = static_cast<size_t>(qy) * n + qx;
                if (z + slack + 1.5f * rise[at] >= depth[at]) {
                    depth[at] = std::max(depth[at], z);
                    pixels[at] = {0.11f, 0.17f, 0.24f};
                }
            }
        }
    }

    std::vector<std::uint8_t> out(static_cast<size_t>(size) * size * 4, 0);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float sum[3] = {0, 0, 0};
            int covered = 0;
            for (int k = 0; k < 4; ++k) {
                const size_t at = static_cast<size_t>(2 * y + k / 2) * n + 2 * x + k % 2;
                if (depth[at] > -std::numeric_limits<float>::max()) {
                    ++covered;
                    for (int i = 0; i < 3; ++i) {
                        sum[i] += pixels[at][i];
                    }
                }
            }
            if (covered == 0) {
                continue;
            }
            std::uint8_t* pixel = &out[(static_cast<size_t>(y) * size + x) * 4];
            for (int i = 0; i < 3; ++i) {
                pixel[i] = static_cast<std::uint8_t>(std::lround(255.0f * sum[i] / static_cast<float>(covered)));
            }
            pixel[3] = static_cast<std::uint8_t>(covered * 255 / 4);
        }
    }
    return out;
}

} // namespace bl::kernel
