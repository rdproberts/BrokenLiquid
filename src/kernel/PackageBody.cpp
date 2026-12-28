#include "kernel/PackageBody.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <stdexcept>

namespace bl::kernel {
namespace {

using Path = std::vector<std::array<double, 2>>;

[[noreturn]] void refuse(const std::string& piece) { throw std::runtime_error("The piece \"" + piece + "\" has no size, or crosses itself."); }

// Flat faces between these points, each seen from outside and counter-clockwise.
TopoDS_Shape polyhedron(const std::vector<gp_Pnt>& points, const std::vector<std::vector<int>>& faces) {
    BRep_Builder builder;
    std::vector<TopoDS_Vertex> corners(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        builder.MakeVertex(corners[i], points[i], Precision::Confusion());
    }
    std::map<std::pair<int, int>, TopoDS_Edge> edges;
    TopoDS_Shell shell;
    builder.MakeShell(shell);
    for (const std::vector<int>& face : faces) {
        BRepBuilderAPI_MakeWire wire;
        gp_XYZ normal;
        for (std::size_t i = 0; i < face.size(); ++i) {
            const int a = face[i], b = face[(i + 1) % face.size()];
            TopoDS_Edge& edge = edges[std::minmax(a, b)];
            if (edge.IsNull()) {
                edge = BRepBuilderAPI_MakeEdge(corners[static_cast<std::size_t>(std::min(a, b))], corners[static_cast<std::size_t>(std::max(a, b))]);
            }
            wire.Add(TopoDS::Edge(a < b ? edge : edge.Reversed()));
            const gp_XYZ from = points[static_cast<std::size_t>(face[0])].XYZ();
            normal += (points[static_cast<std::size_t>(a)].XYZ() - from).Crossed(points[static_cast<std::size_t>(b)].XYZ() - from);
        }
        builder.Add(shell, BRepBuilderAPI_MakeFace(gp_Pln(points[static_cast<std::size_t>(face[0])], gp_Dir(normal)), wire.Wire(), true).Face());
    }
    shell.Closed(true);
    return BRepBuilderAPI_MakeSolid(shell).Solid();
}

TopoDS_Shape blockOf(const PackageForm::Block& b) { // round (0, 0)
    if (!(b.width > 0.0 && b.depth > 0.0 && b.top > b.bottom)) {
        refuse(b.name);
    }
    const double x = 0.5 * b.width, y = 0.5 * b.depth;
    if (b.lean <= 0.0) {
        return BRepPrimAPI_MakeBox(gp_Pnt(-x, -y, b.bottom), gp_Pnt(x, y, b.top)).Solid();
    }
    std::vector<std::array<double, 2>> levels; // height, and how far in
    const double from = std::clamp(b.from, b.bottom, b.top), to = std::clamp(b.to, from, b.top);
    for (const auto& [z, in] : {std::array{b.bottom, (from - b.bottom) * b.lean}, std::array{from, 0.0}, std::array{to, 0.0}, std::array{b.top, (b.top - to) * b.lean}}) {
        if (levels.empty() || z - levels.back()[0] > 1e-6) {
            levels.push_back({z, in});
        }
    }
    std::vector<gp_Pnt> points;
    for (const auto& [z, in] : levels) {
        if (in >= std::min(x, y)) {
            refuse(b.name);
        }
        for (const auto& [sx, sy] : {std::pair(-1, -1), std::pair(1, -1), std::pair(1, 1), std::pair(-1, 1)}) {
            points.emplace_back(sx * (x - in), sy * (y - in), z);
        }
    }
    const int last = static_cast<int>(points.size()) - 4;
    std::vector<std::vector<int>> faces{{3, 2, 1, 0}, {last, last + 1, last + 2, last + 3}};
    for (int level = 0; level < last; level += 4) {
        for (int i = 0; i < 4; ++i) {
            const int k = (i + 1) % 4;
            faces.push_back({level + i, level + k, level + 4 + k, level + 4 + i});
        }
    }
    return polyhedron(points, faces);
}

TopoDS_Shape stripOf(const PackageForm::Strip& s) { // outwards along x
    const std::size_t n = s.path.size();
    if (n < 2 || !(s.thickness > 0.0 && s.width > 0.0)) {
        refuse(s.name);
    }
    const auto direction = [&](std::size_t i) {
        const double x = s.path[i + 1][0] - s.path[i][0], z = s.path[i + 1][1] - s.path[i][1], length = std::hypot(x, z);
        if (length < 1e-6) {
            refuse(s.name);
        }
        return std::array{x / length, z / length};
    };
    std::vector<gp_Pnt> left, right;
    for (std::size_t i = 0; i < n; ++i) {
        const auto before = direction(i == 0 ? 0 : i - 1), after = direction(i == n - 1 ? n - 2 : i);
        // Where the edges of both pieces meet.
        const double x = -before[1] - after[1], z = before[0] + after[0], share = x * -after[1] + z * after[0];
        if (share < 0.2) {
            refuse(s.name);
        }
        const double by = 0.5 * s.thickness / share;
        left.emplace_back(s.path[i][0] + by * x, 0.5 * s.width, s.path[i][1] + by * z);
        right.emplace_back(s.path[i][0] - by * x, 0.5 * s.width, s.path[i][1] - by * z);
    }
    BRepBuilderAPI_MakePolygon outline;
    for (const gp_Pnt& p : left) {
        outline.Add(p);
    }
    for (auto p = right.rbegin(); p != right.rend(); ++p) {
        outline.Add(*p);
    }
    outline.Close();
    return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(gp_Pln(left[0], gp::DY()), outline.Wire(), true).Face(), gp_Vec(0, -s.width, 0)).Shape();
}

TopoDS_Shape wireOf(const PackageForm::Wire& w) {
    const std::size_t n = w.path.size();
    if (n < 2 || !(w.diameter > 0.0)) {
        refuse(w.name);
    }
    const auto at = [&](std::size_t i) { return gp_Pnt(w.path[i][0], 0.0, w.path[i][1]); };
    const auto along = [&](std::size_t i) {
        if (at(i).Distance(at(i + 1)) < 1e-6) {
            refuse(w.name);
        }
        return gp_Vec(at(i), at(i + 1)).Normalized();
    };
    BRepBuilderAPI_MakeWire path;
    gp_Pnt from = at(0);
    for (std::size_t i = 1; i + 1 < n; ++i) {
        const gp_Vec in = along(i - 1), out = along(i);
        const double turn = in.Angle(out), cut = w.bend * std::tan(0.5 * turn);
        const gp_Pnt start = at(i).Translated(in * -cut), end = at(i).Translated(out * cut);
        if (turn < 1e-6 || w.bend < 0.5 * w.diameter || gp_Vec(from, start) * in < 0.0 || cut > at(i).Distance(at(i + 1))) {
            refuse(w.name);
        }
        if (from.Distance(start) > 1e-6) {
            path.Add(BRepBuilderAPI_MakeEdge(from, start));
        }
        const gp_Vec inside = (out - in).Normalized();
        const gp_Pnt middle = at(i).Translated(inside * (w.bend * (1.0 / std::cos(0.5 * turn) - 1.0)));
        path.Add(BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(start, middle, end).Value()));
        from = end;
    }
    if (from.Distance(at(n - 1)) > 1e-6) {
        path.Add(BRepBuilderAPI_MakeEdge(from, at(n - 1)));
    }
    const TopoDS_Edge circle = BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(at(0), gp_Dir(along(0))), 0.5 * w.diameter));
    BRepOffsetAPI_MakePipe pipe(path.Wire(), BRepBuilderAPI_MakeFace(BRepBuilderAPI_MakeWire(circle).Wire(), true).Face());
    return pipe.Shape();
}

// With eight sides, and widest in the middle: with hundreds of them under a chip, round ones would take most of the
// triangles of a whole board.
TopoDS_Shape ballOf(const PackageForm::Ball& b) {
    constexpr int kSides = 8;
    const double radius = 0.5 * b.diameter, half = 0.5 * b.height;
    if (!(half > 0.0 && half < radius)) {
        refuse(b.name);
    }
    const double end = std::sqrt(radius * radius - half * half); // where a ball of that diameter would be cut
    std::vector<gp_Pnt> points;
    std::vector<std::vector<int>> faces(2);
    for (const auto& [out, up] : {std::pair(end, 0.0), std::pair(radius, half), std::pair(end, b.height)}) {
        for (int i = 0; i < kSides; ++i) {
            const double a = (2 * i + 1) * std::numbers::pi / kSides;
            points.emplace_back(out * std::cos(a), out * std::sin(a), up);
        }
    }
    for (int i = 0; i < kSides; ++i) {
        faces[0].push_back(kSides - 1 - i);
        faces[1].push_back(2 * kSides + i);
        const int next = (i + 1) % kSides;
        for (const int ring : {0, kSides}) {
            faces.push_back({ring + i, ring + next, ring + kSides + next, ring + kSides + i});
        }
    }
    return polyhedron(points, faces);
}

class Maker {
public:
    PackageBody run(const PackageForm& form) {
        for (const auto& b : form.blocks) {
            add(b.name, b.material, {0, b.width, b.depth, b.bottom, b.top, b.lean, b.from, b.to}, b.x, b.y, 0.0, [&] { return blockOf(b); });
        }
        for (const auto& r : form.rounds) {
            if (!(r.diameter > 0.0 && r.length > 0.0)) {
                refuse(r.name);
            }
            add(r.name, r.material, {1, r.diameter, r.length, r.z, r.lying ? 1.0 : 0.0}, r.x, r.y, 0.0, [&] {
                return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, r.z), r.lying ? gp::DX() : gp::DZ()), 0.5 * r.diameter, r.length).Solid();
            });
        }
        const auto sizes = [](double kind, double a, double b, const Path& path) {
            std::vector<double> key{kind, a, b};
            for (const auto& [out, up] : path) {
                key.push_back(out);
                key.push_back(up);
            }
            return key;
        };
        for (const auto& s : form.strips) {
            add(s.name, PackageMaterial::Metal, sizes(2, s.thickness, s.width, s.path), s.x, s.y, s.angle, [&] { return stripOf(s); });
        }
        for (const auto& w : form.wires) {
            add(w.name, PackageMaterial::Metal, sizes(3, w.diameter, w.bend, w.path), w.x, w.y, w.angle, [&] { return wireOf(w); });
        }
        for (const auto& b : form.balls) {
            add(b.name, PackageMaterial::Metal, {4, b.diameter, b.height}, b.x, b.y, 0.0, [&] { return ballOf(b); });
        }

        BRep_Builder builder;
        TopoDS_Compound all;
        builder.MakeCompound(all);
        for (const PackageBody::Piece& piece : m_out.pieces) {
            builder.Add(all, piece.solid);
        }
        m_out.shape.shape = all;
        for (const PackageBody::Piece& piece : m_out.pieces) {
            nameFaces(piece);
        }
        return std::move(m_out);
    }

private:
    template <class F>
    void add(const std::string& name, PackageMaterial material, std::vector<double> sizes, double x, double y, double angle, F&& make) {
        TopoDS_Shape& known = m_known[std::move(sizes)];
        if (known.IsNull()) {
            known = make();
        }
        gp_Trsf place;
        place.SetRotation(gp::OZ(), angle * std::numbers::pi / 180.0);
        place.SetTranslationPart(gp_Vec(x, y, 0.0));
        m_out.pieces.push_back({name, material, known.Moved(TopLoc_Location(place))});
    }

    void nameFaces(const PackageBody::Piece& piece) {
        Bnd_Box box;
        BRepBndLib::AddOptimal(piece.solid, box, false, false);
        for (TopExp_Explorer it(piece.solid, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face face = TopoDS::Face(it.Current());
            const char* role = "Side";
            if (const BRepAdaptor_Surface surface(face, false); surface.GetType() == GeomAbs_Plane) {
                const double up = surface.Plane().Axis().Direction().Z(), z = surface.Plane().Location().Z();
                if (std::abs(up) > 1.0 - 1e-9) {
                    role = std::abs(z - box.CornerMin().Z()) < 1e-4 ? "Bottom" : std::abs(z - box.CornerMax().Z()) < 1e-4 ? "Top" : "Side";
                }
            }
            m_out.shape.add(face, piece.name + "/" + role);
        }
    }

    std::map<std::vector<double>, TopoDS_Shape> m_known;
    PackageBody m_out;
};

void addPoints(const TopoDS_Shape& shape, std::vector<gp_Pnt>& points) {
    for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(it.Current());
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        const int steps = curve.GetType() == GeomAbs_Line ? 1 : 32;
        for (int i = 0; i <= steps; ++i) {
            points.push_back(curve.Value(curve.FirstParameter() + (curve.LastParameter() - curve.FirstParameter()) * i / steps));
        }
    }
}

} // namespace

ShapeColors PackageBody::colors(const std::array<Rgb, kPackageMaterials>& of) const {
    ShapeColors colors;
    for (const Piece& piece : pieces) {
        for (TopExp_Explorer it(piece.solid, TopAbs_FACE); it.More(); it.Next()) {
            colors.faces.emplace_back(TopoDS::Face(it.Current()), of[static_cast<std::size_t>(piece.material)]);
        }
    }
    return colors;
}

PackageBody packageBody(const PackageForm& form) {
    try {
        PackageBody body = Maker().run(form);
        if (body.pieces.empty()) {
            throw std::runtime_error("The package has no pieces.");
        }
        return body;
    } catch (const Standard_Failure& e) {
        throw std::runtime_error(std::string("The package's body could not be made: ") + e.what());
    }
}

std::vector<PackageFoot> feetOf(const PackageBody& body, const gp_Trsf& place) {
    constexpr double kNear = 0.02, kBelow = 0.1; // mm
    std::vector<PackageFoot> feet;
    for (const PackageBody::Piece& piece : body.pieces) {
        if (piece.material != PackageMaterial::Metal) {
            continue;
        }
        const TopoDS_Shape solid = piece.solid.Moved(TopLoc_Location(place));
        Bnd_Box box;
        BRepBndLib::AddOptimal(solid, box, false, false);
        PackageFoot foot{piece.name};
        if (box.CornerMin().Z() < -2.0 * kBelow) {
            foot.through = true;
            BRepAlgoAPI_Section cut(solid, gp_Pln(gp_Pnt(0, 0, -kBelow), gp::DZ()));
            addPoints(cut.Shape(), foot.outline);
        } else {
            for (TopExp_Explorer it(solid, TopAbs_FACE); it.More(); it.Next()) {
                Bnd_Box flat;
                BRepBndLib::AddOptimal(it.Current(), flat, false, false);
                if (std::max(std::abs(flat.CornerMin().Z()), std::abs(flat.CornerMax().Z())) < kNear) {
                    addPoints(it.Current(), foot.outline);
                }
            }
        }
        if (!foot.outline.empty()) {
            feet.push_back(std::move(foot));
        }
    }
    return feet;
}

} // namespace bl::kernel
