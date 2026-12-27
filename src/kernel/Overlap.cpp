#include "kernel/Overlap.h"

#include "kernel/Mesher.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <tuple>
#include <vector>

namespace bl::kernel {
namespace {

struct Facet {
    std::array<gp_XYZ, 3> p;
};

// Whether it seems to on a mesh this fine.
bool seemsToOverlap(const TopoDS_Shape& shape, double deflection, double angle) {
    // A copy without triangles, so that the body itself gets none that are too coarse to show.
    const TopoDS_Shape copy = BRepBuilderAPI_Copy(shape, false, false).Shape();
    triangulate(copy, deflection, angle);

    // Turned a little, so that hardly any line straight up runs along a wall or through a corner.
    gp_Trsf turn, tilt;
    turn.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0.3183, 0.7071, 0.1234)), 0.7391);
    std::vector<Facet> facets;
    for (TopExp_Explorer it(copy, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        TopLoc_Location at;
        const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(face, at);
        if (mesh.IsNull()) {
            return false; // nothing to go by
        }
        const gp_Trsf place = turn * at.Transformation();
        const bool reversed = face.Orientation() == TopAbs_REVERSED;
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            int a = 0, b = 0, c = 0;
            mesh->Triangle(i).Get(a, b, c);
            if (reversed) {
                std::swap(b, c);
            }
            facets.push_back({{mesh->Node(a).Transformed(place).XYZ(), mesh->Node(b).Transformed(place).XYZ(), mesh->Node(c).Transformed(place).XYZ()}});
        }
    }
    if (facets.empty()) {
        return false;
    }
    // The facets over each cell of a grid.
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (const Facet& f : facets) {
        for (const gp_XYZ& p : f.p) {
            x0 = std::min(x0, p.X());
            y0 = std::min(y0, p.Y());
            x1 = std::max(x1, p.X());
            y1 = std::max(y1, p.Y());
        }
    }
    const int cells = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(facets.size()))), 1, 400);
    const double dx = std::max((x1 - x0) / cells, 1e-12), dy = std::max((y1 - y0) / cells, 1e-12);
    const auto column = [&](double x) { return std::clamp(static_cast<int>((x - x0) / dx), 0, cells - 1); };
    const auto row = [&](double y) { return std::clamp(static_cast<int>((y - y0) / dy), 0, cells - 1); };
    std::vector<std::vector<int>> over(static_cast<size_t>(cells) * static_cast<size_t>(cells));
    for (size_t i = 0; i < facets.size(); ++i) {
        const auto& p = facets[i].p;
        const int c0 = column(std::min({p[0].X(), p[1].X(), p[2].X()})), c1 = column(std::max({p[0].X(), p[1].X(), p[2].X()}));
        const int r0 = row(std::min({p[0].Y(), p[1].Y(), p[2].Y()})), r1 = row(std::max({p[0].Y(), p[1].Y(), p[2].Y()}));
        for (int r = r0; r <= r1; ++r) {
            for (int c = c0; c <= c1; ++c) {
                over[static_cast<size_t>(r) * static_cast<size_t>(cells) + static_cast<size_t>(c)].push_back(static_cast<int>(i));
            }
        }
    }
    // How many times the body goes round a point: up through its walls, out less in.
    const auto turns = [&](const gp_XYZ& at) {
        if (at.X() < x0 || at.X() > x1 || at.Y() < y0 || at.Y() > y1) {
            return 0;
        }
        int n = 0;
        for (const int i : over[static_cast<size_t>(row(at.Y())) * static_cast<size_t>(cells) + static_cast<size_t>(column(at.X()))]) {
            const auto& p = facets[static_cast<size_t>(i)].p;
            const auto side = [&](int a, int b) {
                const gp_XYZ &s = p[static_cast<size_t>(a)], &e = p[static_cast<size_t>(b)];
                return (e.X() - s.X()) * (at.Y() - s.Y()) - (e.Y() - s.Y()) * (at.X() - s.X());
            };
            const double u = side(0, 1), v = side(1, 2), w = side(2, 0), all = u + v + w;
            if (all == 0.0 || (all > 0.0 ? u < 0.0 || v < 0.0 || w < 0.0 : u > 0.0 || v > 0.0 || w > 0.0)) {
                continue;
            }
            const double z = (p[2].Z() * u + p[0].Z() * v + p[1].Z() * w) / all;
            if (z > at.Z()) {
                n += all > 0.0 ? 1 : -1; // facing up: on the way out
            }
        }
        return n;
    };
    // Just under and just over each facet. A few wrong ones can be the mesh's own doing.
    double wrong = 0.0, empty = 0.0, total = 0.0;
    int count = 0;
    const double step = 2.0 * deflection;
    for (const Facet& f : facets) {
        const gp_XYZ normal = (f.p[1] - f.p[0]).Crossed(f.p[2] - f.p[0]);
        const double twice = normal.Modulus();
        if (twice < 1e-14) {
            continue;
        }
        total += twice;
        const gp_XYZ middle = (f.p[0] + f.p[1] + f.p[2]) / 3.0;
        const int under = turns(middle - normal * (step / twice)), above = turns(middle + normal * (step / twice));
        if (under > 1 || under < 0 || above > 1 || above < 0) {
            wrong += twice;
            ++count;
        } else if (under == 0 && above == 0 && turns(middle - normal * (0.05 * step / twice)) == 0) {
            empty += twice; // a wall folded flat on itself has no inside, however near
        }
    }
    return (count > 2 && wrong > 1e-4 * total) || empty > 0.02 * total;
}

// A sheet as triangles, with exact points on it and on its free edges.
struct SheetMesh {
    std::vector<Facet> facets;
    std::vector<int> faceOf;            // of each triangle, in `faces`
    std::vector<TopoDS_Face> faces;
    std::vector<gp_Pnt> middles;        // on the surface over the middle of each triangle
    std::vector<gp_Pnt> rim;            // along the free edges, no farther apart than their length / 64
    std::vector<std::array<gp_XYZ, 2>> border;
    Bnd_Box box;
};

SheetMesh sheetMesh(const TopoDS_Shape& shape, double deflection) {
    SheetMesh out;
    const TopoDS_Shape copy = BRepBuilderAPI_Copy(shape, true, false).Shape();
    triangulate(copy, deflection, 0.2);
    BRepBndLib::Add(copy, out.box);
    for (TopExp_Explorer it(copy, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        TopLoc_Location at;
        const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(face, at);
        if (mesh.IsNull()) {
            continue;
        }
        const Handle(Geom_Surface) surface = BRep_Tool::Surface(face);
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            int n[3];
            mesh->Triangle(i).Get(n[0], n[1], n[2]);
            Facet f;
            for (size_t k = 0; k < 3; ++k) {
                f.p[k] = mesh->Node(n[k]).Transformed(at.Transformation()).XYZ();
            }
            out.facets.push_back(f);
            out.faceOf.push_back(static_cast<int>(out.faces.size()));
            if (mesh->HasUVNodes()) {
                const gp_XY uv = (mesh->UVNode(n[0]).XY() + mesh->UVNode(n[1]).XY() + mesh->UVNode(n[2]).XY()) / 3.0;
                out.middles.push_back(surface->Value(uv.X(), uv.Y()));
            } else {
                out.middles.emplace_back((f.p[0] + f.p[1] + f.p[2]) / 3.0);
            }
        }
        out.faces.push_back(face);
    }
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> uses;
    TopExp::MapShapesAndAncestors(copy, TopAbs_EDGE, TopAbs_FACE, uses);
    for (int i = 1; i <= uses.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(uses.FindKey(i));
        if (uses(i).Extent() != 1 || BRep_Tool::Degenerated(edge) || BRep_Tool::IsClosed(edge, TopoDS::Face(uses(i).First()))) {
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        const double a = curve.FirstParameter(), b = curve.LastParameter();
        constexpr int kSteps = 64;
        gp_Pnt before = curve.Value(a);
        for (int k = 1; k <= kSteps; ++k) {
            const gp_Pnt next = curve.Value(a + (b - a) * k / kSteps);
            out.border.push_back({before.XYZ(), next.XYZ()});
            out.rim.push_back(curve.Value(a + (b - a) * (k - 0.5) / kSteps));
            before = next;
        }
    }
    return out;
}

double distanceTo(const gp_XYZ& p, const std::array<gp_XYZ, 2>& segment) {
    const gp_XYZ along = segment[1] - segment[0];
    const double square = along.SquareModulus();
    const double t = square > 0.0 ? std::clamp((p - segment[0]).Dot(along) / square, 0.0, 1.0) : 0.0;
    return (p - segment[0] - along * t).Modulus();
}

double toBorder(const gp_XYZ& p, const SheetMesh& sheet) {
    double least = 1e300;
    for (const auto& segment : sheet.border) {
        least = std::min(least, distanceTo(p, segment));
    }
    return least;
}

// Whether `p`, near the plane of the triangle, is over it.
bool isOver(const gp_XYZ& p, const Facet& f, double near) {
    const gp_XYZ n = (f.p[1] - f.p[0]).Crossed(f.p[2] - f.p[0]);
    const double twice = n.Modulus();
    if (twice < 1e-14 || std::abs((p - f.p[0]).Dot(n)) > near * twice) {
        return false;
    }
    for (size_t k = 0; k < 3; ++k) {
        if ((f.p[(k + 1) % 3] - f.p[k]).Crossed(p - f.p[k]).Dot(n) < 0.0) {
            return false;
        }
    }
    return true;
}

// Where the line from `a` to `b` goes through the triangle.
std::optional<gp_XYZ> crossing(const gp_XYZ& a, const gp_XYZ& b, const Facet& f) {
    const gp_XYZ n = (f.p[1] - f.p[0]).Crossed(f.p[2] - f.p[0]);
    const double from = (a - f.p[0]).Dot(n), to = (b - f.p[0]).Dot(n);
    if (from * to >= 0.0) {
        return std::nullopt;
    }
    const gp_XYZ at = a + (b - a) * (from / (from - to));
    return isOver(at, f, 1e300) ? std::optional(at) : std::nullopt;
}

bool sheetsSeemToOverlap(const std::vector<TopoDS_Shape>& sheets, double deflection) {
    std::vector<SheetMesh> meshes;
    for (const TopoDS_Shape& sheet : sheets) {
        meshes.push_back(sheetMesh(sheet, deflection));
    }
    const double away = 8.0 * deflection; // from the free edges, where they meet
    for (size_t i = 0; i < meshes.size(); ++i) {
        for (size_t j = 0; j < meshes.size(); ++j) {
            if (i == j || meshes[i].box.IsOut(meshes[j].box)) {
                continue;
            }
            const SheetMesh &a = meshes[i], &b = meshes[j];
            // The triangles of b by their place along the longest side of its box.
            const gp_XYZ lo = b.box.CornerMin().XYZ(), hi = b.box.CornerMax().XYZ();
            int axis = 1;
            for (int k = 2; k <= 3; ++k) {
                axis = hi.Coord(k) - lo.Coord(k) > hi.Coord(axis) - lo.Coord(axis) ? k : axis;
            }
            const int slices = std::clamp(static_cast<int>(b.facets.size() / 8), 1, 2000);
            const double wide = std::max((hi.Coord(axis) - lo.Coord(axis)) / slices, 1e-12);
            const auto sliceOf = [&](double x) { return std::clamp(static_cast<int>((x - lo.Coord(axis)) / wide), 0, slices - 1); };
            std::vector<std::vector<int>> in(static_cast<size_t>(slices));
            for (size_t t = 0; t < b.facets.size(); ++t) {
                const auto& p = b.facets[t].p;
                const auto [least, most] = std::minmax({p[0].Coord(axis), p[1].Coord(axis), p[2].Coord(axis)});
                for (int s = sliceOf(least - 2 * deflection); s <= sliceOf(most + 2 * deflection); ++s) {
                    in[static_cast<size_t>(s)].push_back(static_cast<int>(t));
                }
            }
            // A point of a on b, away from where b ends?
            const auto liesOn = [&](const gp_Pnt& p) {
                for (const int t : in[static_cast<size_t>(sliceOf(p.Coord(axis)))]) {
                    if (isOver(p.XYZ(), b.facets[static_cast<size_t>(t)], 2 * deflection) && toBorder(p.XYZ(), b) > away) {
                        const TopoDS_Face& face = b.faces[static_cast<size_t>(b.faceOf[static_cast<size_t>(t)])];
                        const GeomAPI_ProjectPointOnSurf nearest(p, BRep_Tool::Surface(face));
                        if (nearest.NbPoints() > 0 && nearest.LowerDistance() < 1e-4) {
                            return true;
                        }
                    }
                }
                return false;
            };
            int lying = 0;
            for (const auto* points : {&a.rim, &a.middles}) {
                for (const gp_Pnt& p : *points) {
                    if (!b.box.IsOut(p) && liesOn(p) && ++lying > 1) {
                        return true;
                    }
                }
            }
            if (i > j) {
                continue; // crossings show either way round
            }
            for (const auto& [from, to, flipped] : {std::tuple(&a, &b, false), std::tuple(&b, &a, true)}) {
                int crossings = 0;
                for (const Facet& f : from->facets) {
                    for (size_t k = 0; k < 3; ++k) {
                        const gp_XYZ &s = f.p[k], &e = f.p[(k + 1) % 3];
                        const auto test = [&](const Facet& other) {
                            const auto at = crossing(s, e, other);
                            return at && toBorder(*at, *from) > away && toBorder(*at, *to) > away;
                        };
                        if (flipped) {
                            // few triangles of b against all of a: only where the boxes meet
                            Bnd_Box line;
                            line.Add(gp_Pnt(s));
                            line.Add(gp_Pnt(e));
                            if (line.IsOut(to->box)) {
                                continue;
                            }
                            crossings += static_cast<int>(std::any_of(to->facets.begin(), to->facets.end(), test));
                        } else {
                            // of a list: the values, not references to values that are gone by the next line
                            const auto [least, most] = std::minmax({s.Coord(axis), e.Coord(axis)});
                            for (int slice = sliceOf(least); slice <= sliceOf(most); ++slice) {
                                for (const int t : in[static_cast<size_t>(slice)]) {
                                    crossings += static_cast<int>(test(b.facets[static_cast<size_t>(t)]));
                                }
                            }
                        }
                        if (crossings > 1) {
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

} // namespace

bool sheetsOverlap(const std::vector<TopoDS_Shape>& sheets) {
    Bnd_Box box;
    for (const TopoDS_Shape& sheet : sheets) {
        BRepBndLib::Add(sheet, box);
    }
    if (box.IsVoid()) {
        return false;
    }
    const double size = std::sqrt(box.SquareExtent());
    return sheetsSeemToOverlap(sheets, size / 1500.0) && sheetsSeemToOverlap(sheets, size / 6000.0);
}

bool overlapsItself(const TopoDS_Shape& shape) {
    Bnd_Box box;
    if (!shape.IsNull()) {
        BRepBndLib::Add(shape, box);
    }
    if (box.IsVoid()) {
        return false;
    }
    // The walls of a thin body cross on a coarse mesh: what seems to overlap has to on a fine one too.
    const double size = std::sqrt(box.SquareExtent());
    return seemsToOverlap(shape, size / 1500.0, 0.35) && seemsToOverlap(shape, size / 12000.0, 0.1);
}

bool isHelix(const TopoDS_Wire& path) {
    std::vector<double> curvature;
    int turning = 0; // which way it leaves its plane
    for (BRepTools_WireExplorer it(path); it.More(); it.Next()) {
        const BRepAdaptor_Curve curve(it.Current());
        const bool reversed = it.Current().Orientation() == TopAbs_REVERSED;
        const double a = curve.FirstParameter(), b = curve.LastParameter();
        for (int i = 1; i < 12; ++i) {
            const double t = (reversed ? 12 - i : i) / 12.0;
            gp_Pnt p;
            gp_Vec d1, d2, d3;
            curve.D3(a + (b - a) * t, p, d1, d2, d3);
            const gp_Vec n = d1.Crossed(d2);
            const double speed = d1.Magnitude(), bend = n.Magnitude();
            if (speed < 1e-12 || bend < 1e-9 * speed * speed) {
                return false; // straight there
            }
            const double k = bend / (speed * speed * speed), torsion = n.Dot(d3) / (bend * bend);
            if (std::abs(torsion) < 1e-4 * k) {
                return false; // in a plane
            }
            const int way = torsion > 0.0 ? 1 : -1;
            if (turning != 0 && way != turning) {
                return false;
            }
            turning = way;
            curvature.push_back(k);
        }
    }
    if (curvature.empty()) {
        return false;
    }
    // Steady on a cylinder, and tighter or wider all the way on a cone.
    bool tighter = true, wider = true;
    for (size_t i = 1; i < curvature.size(); ++i) {
        tighter = tighter && curvature[i] > curvature[i - 1] * (1.0 - 0.01);
        wider = wider && curvature[i] < curvature[i - 1] * (1.0 + 0.01);
    }
    return tighter || wider;
}

bool hasCorner(const TopoDS_Wire& path) {
    std::vector<std::array<gp_Vec, 2>> ends; // the directions each edge sets off and arrives in
    for (BRepTools_WireExplorer it(path); it.More(); it.Next()) {
        const BRepAdaptor_Curve curve(it.Current());
        gp_Pnt p;
        gp_Vec first, last;
        curve.D1(curve.FirstParameter(), p, first);
        curve.D1(curve.LastParameter(), p, last);
        if (it.Current().Orientation() == TopAbs_REVERSED) {
            std::swap(first, last);
            first.Reverse();
            last.Reverse();
        }
        ends.push_back({first, last});
    }
    for (size_t i = 0; i < ends.size(); ++i) {
        const bool closing = i + 1 == ends.size();
        if (closing && !BRep_Tool::IsClosed(path)) {
            break;
        }
        const gp_Vec &in = ends[i][1], &out = ends[closing ? 0 : i + 1][0];
        if (in.Magnitude() > 1e-9 && out.Magnitude() > 1e-9 && in.Angle(out) > 0.01) {
            return true;
        }
    }
    return false;
}

} // namespace bl::kernel
