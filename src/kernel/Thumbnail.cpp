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
#include <utility>

namespace bl::kernel {
namespace {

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

// How fine a picture's triangles have to be: mm and radians.
struct Fineness {
    double linear, angle;

    bool serves(const Fineness& wanted) const { return linear <= 2.5 * wanted.linear && angle <= 1.2 * wanted.angle; }
};
constexpr double kIconAngle = 0.35;

// The triangles of a shape in its own coordinates, and the lines of its edges.
struct Mesh {
    struct Triangle {
        std::array<int, 3> nodes;
        int face; // in the order they are explored
    };
    std::vector<std::array<double, 3>> nodes, normals; // the normals of the triangles round each node, not of length 1
    std::vector<Triangle> triangles;
    std::vector<std::array<int, 2>> lines;
    Fineness fineness;
    bool used = false; // in the picture being drawn
};

std::array<double, 3> numbers(const gp_XYZ& p) { return {p.X(), p.Y(), p.Z()}; }

Mesh meshOf(const TopoDS_Shape& shape) {
    Mesh out;
    int index = 0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next(), ++index) {
        const TopoDS_Face face = TopoDS::Face(it.Current());
        TopLoc_Location location;
        const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(face, location);
        if (mesh.IsNull()) {
            continue;
        }
        const gp_Trsf place = location.Transformation();
        const int base = static_cast<int>(out.nodes.size()) - 1; // theirs count from 1
        std::vector<gp_XYZ> nodes(static_cast<size_t>(mesh->NbNodes()) + 1), normals(nodes.size(), gp_XYZ(0, 0, 0));
        for (int i = 1; i <= mesh->NbNodes(); ++i) {
            nodes[static_cast<size_t>(i)] = mesh->Node(i).Transformed(place).XYZ();
            out.nodes.push_back(numbers(nodes[static_cast<size_t>(i)]));
        }
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            int n[3];
            mesh->Triangle(i).Get(n[0], n[1], n[2]);
            const gp_XYZ normal = (nodes[static_cast<size_t>(n[1])] - nodes[static_cast<size_t>(n[0])])
                                      .Crossed(nodes[static_cast<size_t>(n[2])] - nodes[static_cast<size_t>(n[0])]);
            for (const int k : n) {
                normals[static_cast<size_t>(k)] += normal;
            }
            out.triangles.push_back({{base + n[0], base + n[1], base + n[2]}, index});
        }
        for (size_t i = 1; i < normals.size(); ++i) {
            const double length = normals[i].Modulus();
            out.normals.push_back(numbers(length > 0.0 ? normals[i] / length : normals[i]));
        }
        for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
            const TopoDS_Edge edge = TopoDS::Edge(e.Current());
            if (BRep_Tool::IsClosed(edge, face)) {
                continue; // a seam
            }
            const Handle(Poly_PolygonOnTriangulation) polygon = BRep_Tool::PolygonOnTriangulation(edge, mesh, location);
            for (int i = 1; !polygon.IsNull() && i < polygon->NbNodes(); ++i) {
                out.lines.push_back({base + polygon->Node(i), base + polygon->Node(i + 1)});
            }
        }
    }
    return out;
}

// Whether the triangles the shape has will do.
bool fineEnough(const TopoDS_Shape& shape, const Fineness& wanted) {
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        TopLoc_Location location;
        const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), location);
        if (mesh.IsNull() || (wanted.angle < kIconAngle && mesh->Deflection() > 1.5 * wanted.linear)) {
            return false;
        }
    }
    return true;
}

} // namespace

struct PictureMeshes::Data {
    NCollection_DataMap<TopoDS_Shape, std::shared_ptr<Mesh>, TopTools_ShapeMapHasher> known;
};
PictureMeshes::PictureMeshes() : m_data(std::make_unique<Data>()) {}
PictureMeshes::~PictureMeshes() = default;
PictureMeshes::PictureMeshes(PictureMeshes&&) noexcept = default;
PictureMeshes& PictureMeshes::operator=(PictureMeshes&&) noexcept = default;

namespace {

// An item with its triangles and where they are in the picture's axes.
struct Placed {
    const ThumbnailItem* item;
    std::shared_ptr<const Mesh> mesh;
    std::array<std::array<double, 4>, 3> to; // rows: right, up, towards the eye

    gp_XYZ at(const std::array<double, 3>& p) const {
        const auto row = [&p](const std::array<double, 4>& r) { return r[0] * p[0] + r[1] * p[1] + r[2] * p[2] + r[3]; };
        return {row(to[0]), row(to[1]), row(to[2])};
    }
    gp_XYZ turned(const std::array<double, 3>& p) const {
        const auto row = [&p](const std::array<double, 4>& r) { return r[0] * p[0] + r[1] * p[1] + r[2] * p[2]; };
        return {row(to[0]), row(to[1]), row(to[2])};
    }
};

struct Bounds {
    double minX = std::numeric_limits<double>::max(), minY = minX, minZ = minX;
    double maxX = -minX, maxY = -minX, maxZ = -minX;

    void add(const gp_XYZ& p) {
        minX = std::min(minX, p.X()), maxX = std::max(maxX, p.X());
        minY = std::min(minY, p.Y()), maxY = std::max(maxY, p.Y());
        minZ = std::min(minZ, p.Z()), maxZ = std::max(maxZ, p.Z());
    }
    double extent() const { return std::max(maxX - minX, maxY - minY); }
};

// Each item with its mesh, as fine as a picture of `size` pixels shows.
std::vector<Placed> place(const std::vector<ThumbnailItem>& items, const Axes& axes, int size, double shownExtent, bool coarse,
                          PictureMeshes::Data& meshes) {
    struct Part {
        Bnd_Box box;
        std::shared_ptr<Mesh> mesh;
    };
    NCollection_DataMap<TopoDS_Shape, Part, TopTools_ShapeMapHasher> parts;
    std::vector<Placed> placed;
    Bounds bounds; // roughly, of the boxes
    Bnd_Box whole;
    for (const ThumbnailItem& item : items) {
        if (item.shape.IsNull()) {
            continue;
        }
        const TopoDS_Shape own = item.shape.Located(TopLoc_Location());
        Part* part = parts.ChangeSeek(own);
        if (!part) {
            Part made;
            BRepBndLib::Add(own, made.box);
            part = parts.Bound(own, made);
        }
        if (part->box.IsVoid()) {
            continue;
        }
        const gp_Trsf at = item.placement * item.shape.Location().Transformation();
        Placed p{&item, {}, {}};
        const gp_XYZ rows[3] = {axes.right, axes.up, axes.eye};
        for (size_t r = 0; r < 3; ++r) {
            for (int c = 1; c <= 4; ++c) {
                p.to[r][static_cast<size_t>(c - 1)] =
                    rows[r].X() * at.Value(1, c) + rows[r].Y() * at.Value(2, c) + rows[r].Z() * at.Value(3, c);
            }
        }
        double x0, y0, z0, x1, y1, z1;
        part->box.Get(x0, y0, z0, x1, y1, z1);
        for (const double x : {x0, x1}) {
            for (const double y : {y0, y1}) {
                for (const double z : {z0, z1}) {
                    bounds.add(p.at(numbers({x, y, z})));
                    whole.Add(gp_Pnt(x, y, z).Transformed(at));
                }
            }
        }
        placed.push_back(std::move(p));
    }
    const double pixel = std::max(shownExtent > 0.0 ? shownExtent : bounds.extent(), 1e-9) / size;
    double ownPixel = pixel; // what is meshed here serves the views from other sides too
    if (!whole.IsVoid()) {
        const gp_XYZ sides = whole.CornerMax().XYZ() - whole.CornerMin().XYZ();
        ownPixel = std::clamp(std::max({sides.X(), sides.Y(), sides.Z()}) / size, 0.5 * pixel, pixel);
    }
    for (Placed& p : placed) {
        const TopoDS_Shape own = p.item->shape.Located(TopLoc_Location());
        Part& part = parts.ChangeFind(own);
        if (!part.mesh) {
            const double across = std::sqrt(part.box.SquareExtent());
            // Round things look round in a large picture; an icon, or a thing as small as one, does not show the difference.
            const bool icon = coarse || size <= 256 || across < 100.0 * pixel, speck = across < 25.0 * pixel;
            const Fineness wanted = speck  ? Fineness{std::max(1e-4, 0.6 * pixel), 0.8}
                                    : icon ? Fineness{std::max(1e-4, std::max(across * 0.004, 0.4 * pixel)), kIconAngle}
                                           : Fineness{std::max(1e-4, 0.4 * pixel), 0.2};
            const std::shared_ptr<Mesh>* known = meshes.known.Seek(own);
            if (known && (*known)->fineness.serves(wanted)) {
                part.mesh = *known;
            } else {
                const Fineness made{std::max(1e-4, wanted.linear * (icon ? 1.0 : ownPixel / pixel)), wanted.angle};
                TopoDS_Shape meshed = own;
                if (!fineEnough(own, wanted)) {
                    meshed = detachedCopy(own); // not into the shape the model has
                    triangulate(meshed, made.linear, made.angle);
                }
                part.mesh = std::make_shared<Mesh>(meshOf(meshed));
                part.mesh->fineness = made;
                meshes.known.Bind(own, part.mesh);
            }
            part.mesh->used = true;
        }
        p.mesh = part.mesh;
    }
    std::vector<TopoDS_Shape> gone;
    for (NCollection_DataMap<TopoDS_Shape, std::shared_ptr<Mesh>, TopTools_ShapeMapHasher>::Iterator it(meshes.known); it.More(); it.Next()) {
        if (!std::exchange(it.Value()->used, false)) {
            gone.push_back(it.Key());
        }
    }
    for (const TopoDS_Shape& shape : gone) {
        meshes.known.UnBind(shape);
    }
    return placed;
}

} // namespace

std::array<double, 2> thumbnailPoint(const gp_XYZ& p, int size, const ViewDirection& view, const ThumbnailFrame& frame) {
    const Axes axes(view);
    const gp_XYZ at = axes.seen(p), centre = axes.seen(frame.centre);
    const double scale = size * kFill / std::max(frame.extent, 1e-9);
    return {(at.X() - centre.X()) * scale + size / 2.0, size / 2.0 - (at.Y() - centre.Y()) * scale};
}

std::vector<std::uint8_t> drawThumbnail(const std::vector<ThumbnailItem>& items, int size, const ViewDirection& view,
                                        ThumbnailFrame* frame, bool keep, PictureMeshes* meshes, bool coarse) {
    if (size < 4) {
        return {};
    }
    const Axes axes(view);
    PictureMeshes own;
    const std::vector<Placed> placed =
        place(items, axes, size, frame && keep ? frame->extent : 0.0, coarse, (meshes ? *meshes : own).data());
    Bounds bounds;
    bool any = false;
    for (const Placed& p : placed) {
        any = any || !p.mesh->triangles.empty();
        for (const std::array<double, 3>& node : p.mesh->nodes) {
            bounds.add(p.at(node));
        }
    }
    double extent = bounds.extent();
    if (!any || !std::isfinite(extent) || extent < 1e-9) {
        return {};
    }
    double cx = (bounds.minX + bounds.maxX) / 2.0, cy = (bounds.minY + bounds.maxY) / 2.0;
    if (frame && keep && frame->extent > 0.0) {
        const gp_XYZ centre = axes.seen(frame->centre);
        cx = centre.X();
        cy = centre.Y();
        extent = frame->extent;
    } else if (frame) {
        frame->centre = axes.right * cx + axes.up * cy + axes.eye * ((bounds.minZ + bounds.maxZ) / 2.0);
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

    std::vector<gp_XYZ> seen; // the nodes of one item in the picture's axes
    std::vector<float> shades;
    std::vector<int> colors; // by face
    for (const Placed& p : placed) {
        const Mesh& mesh = *p.mesh;
        seen.clear();
        shades.clear();
        for (size_t i = 0; i < mesh.nodes.size(); ++i) {
            seen.push_back(p.at(mesh.nodes[i]));
            gp_XYZ normal = p.turned(mesh.normals[i]);
            const double length = normal.Modulus();
            normal = length > 0.0 ? normal / length : gp_XYZ(0, 0, 1);
            if (normal.Z() < 0.0) { // towards the eye, whichever way the face is turned
                normal.Reverse();
            }
            shades.push_back(static_cast<float>(0.42 + 0.62 * std::max(0.0, normal.Dot(light))));
        }
        colors.clear();
        if (!p.item->faces.empty()) {
            NCollection_DataMap<TopoDS_Shape, int, TopTools_ShapeMapHasher> own;
            for (size_t i = 0; i < p.item->faces.size(); ++i) {
                own.Bind(p.item->faces[i].first, static_cast<int>(i));
            }
            for (TopExp_Explorer it(p.item->shape, TopAbs_FACE); it.More(); it.Next()) {
                colors.push_back(own.IsBound(it.Current()) ? own.Find(it.Current()) : -1);
            }
        }
        for (const Mesh::Triangle& t : mesh.triangles) {
            const int chosen = static_cast<size_t>(t.face) < colors.size() ? colors[static_cast<size_t>(t.face)] : -1;
            const std::array<double, 3>& color = chosen >= 0 ? p.item->faces[static_cast<size_t>(chosen)].second : p.item->color;
            double x[3], y[3], z[3];
            float shade[3];
            for (int k = 0; k < 3; ++k) {
                const auto node = static_cast<size_t>(t.nodes[static_cast<size_t>(k)]);
                x[k] = toX(seen[node].X());
                y[k] = toY(seen[node].Y());
                z[k] = seen[node].Z();
                shade[k] = shades[node];
            }
            const double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (std::abs(area) < 1e-9) {
                continue;
            }
            const double z1 = z[1] - z[0], z2 = z[2] - z[0];
            const auto slope = static_cast<float>(std::abs(z1 * (y[2] - y[0]) - z2 * (y[1] - y[0])) / std::abs(area) +
                                                  std::abs(z2 * (x[1] - x[0]) - z1 * (x[2] - x[0])) / std::abs(area));
            const int x0 = std::max(0, static_cast<int>(std::floor(std::min({x[0], x[1], x[2]}))));
            const int x1 = std::min(n - 1, static_cast<int>(std::ceil(std::max({x[0], x[1], x[2]}))));
            const int y0 = std::max(0, static_cast<int>(std::floor(std::min({y[0], y[1], y[2]}))));
            const int y1 = std::min(n - 1, static_cast<int>(std::ceil(std::max({y[0], y[1], y[2]}))));
            // The shares of the corners change evenly along a row: where in it all three are there, without going over
            // the whole box round a long thin triangle.
            const double alongB = (y[2] - y[0]) / area, alongC = -(y[1] - y[0]) / area;
            for (int py = y0; py <= y1; ++py) {
                const double sy = py + 0.5;
                const double atB = (-x[0] * (y[2] - y[0]) - (x[2] - x[0]) * (sy - y[0])) / area; // at sx = 0
                const double atC = ((x[1] - x[0]) * (sy - y[0]) + x[0] * (y[1] - y[0])) / area;
                double from = x0, to = x1;
                for (const auto& [start, slope1] : {std::pair(atB, alongB), std::pair(atC, alongC), std::pair(1.0 - atB - atC, -alongB - alongC)}) {
                    if (slope1 > 1e-12) {
                        from = std::max(from, -start / slope1 - 1.5);
                    } else if (slope1 < -1e-12) {
                        to = std::min(to, -start / slope1 + 0.5);
                    }
                }
                if (!(from <= to)) {
                    continue;
                }
                for (int px = static_cast<int>(std::ceil(from)), last = static_cast<int>(std::floor(to)); px <= last; ++px) {
                    const double sx = px + 0.5;
                    const double b = atB + sx * alongB, c = atC + sx * alongC;
                    const double a = 1.0 - b - c;
                    if (a < -1e-9 || b < -1e-9 || c < -1e-9) {
                        continue;
                    }
                    const auto deep = static_cast<float>(a * z[0] + b * z[1] + c * z[2]);
                    const size_t at = static_cast<size_t>(py) * n + px;
                    if (deep <= depth[at]) {
                        continue;
                    }
                    depth[at] = deep;
                    rise[at] = slope;
                    const auto s = static_cast<float>(a * shade[0] + b * shade[1] + c * shade[2]);
                    for (int k = 0; k < 3; ++k) {
                        pixels[at][k] = std::min(1.0f, static_cast<float>(color[static_cast<size_t>(k)]) * s);
                    }
                }
            }
        }
    }

    // The edges, where nothing is in front of them but the faces they are on: those may come forward within
    // the pixel or two that a line is wide.
    const auto slack = static_cast<float>(0.75 / scale);
    for (const Placed& p : placed) {
        for (const std::array<int, 2>& line : p.mesh->lines) {
            const gp_XYZ from = p.at(p.mesh->nodes[static_cast<size_t>(line[0])]), to = p.at(p.mesh->nodes[static_cast<size_t>(line[1])]);
            const double ax = toX(from.X()), ay = toY(from.Y()), bx = toX(to.X()), by = toY(to.Y());
            const int steps = std::clamp(static_cast<int>(std::ceil(std::max(std::abs(bx - ax), std::abs(by - ay)))), 1, 4 * n);
            for (int i = 0; i <= steps; ++i) {
                const double f = static_cast<double>(i) / steps;
                const auto z = static_cast<float>(from.Z() + (to.Z() - from.Z()) * f);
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
