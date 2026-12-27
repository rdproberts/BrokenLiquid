#include "kernel/MeshMender.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <Geom2d_Curve.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_IndexedMap.hxx>
#include <OSD_Parallel.hxx>
#include <Poly_PolygonOnTriangulation.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Pnt.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace bl::kernel {
namespace {

// The triangles missing along the outline of a face: round each gap, the pieces of the outline that no triangle has
// and the sides of triangles that have none beside them.
// Only gaps no wider than `size` are closed; `open` says whether there are any at all.
std::vector<std::array<int, 3>> missingTriangles(const TopoDS_Face& face, const Handle(Poly_Triangulation)& mesh,
                                                 const TopLoc_Location& place, double size, bool& open) {
    open = false;
    // What each node is joined to along the outline, and whether a triangle has that piece: nearly always all have one.
    std::vector<std::array<std::pair<int, bool>, 2>> joined(static_cast<size_t>(mesh->NbNodes()) + 1);
    std::vector<std::pair<int, int>> outline;
    bool whole = true;
    const auto join = [&](int a, int b) {
        auto& at = joined[static_cast<size_t>(a)];
        if (at[0].first == 0) {
            at[0].first = b;
        } else if (at[1].first == 0) {
            at[1].first = b;
        } else {
            whole = false; // several outlines meet here
        }
    };
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        const Handle(Poly_PolygonOnTriangulation) line = BRep_Tool::PolygonOnTriangulation(TopoDS::Edge(it.Current()), mesh, place);
        for (int i = 1; !line.IsNull() && i < line->NbNodes(); ++i) {
            const int a = line->Node(i), b = line->Node(i + 1);
            if (a != b && mesh->Node(a).SquareDistance(mesh->Node(b)) > 1e-18) { // not the pole of a sphere
                outline.emplace_back(a, b);
                join(a, b);
                join(b, a);
            }
        }
    }
    const auto eachSide = [&mesh](const auto& visit) {
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            std::array<int, 3> t{};
            mesh->Triangle(i).Get(t[0], t[1], t[2]);
            for (size_t k = 0; k < 3; ++k) {
                visit(t[k], t[(k + 1) % 3]);
            }
        }
    };
    if (whole) {
        eachSide([&](int a, int b) {
            for (auto& [other, seen] : joined[static_cast<size_t>(std::min(a, b))]) {
                seen = seen || other == std::max(a, b);
            }
        });
        whole = std::ranges::all_of(outline, [&](const auto& piece) {
            const auto& at = joined[static_cast<size_t>(std::min(piece.first, piece.second))];
            return std::ranges::any_of(at, [&](const auto& j) { return j.first == std::max(piece.first, piece.second) && j.second; });
        });
        if (whole) {
            return {};
        }
    }
    struct Side {
        int from = 0, to = 0, triangles = 0;
        bool rim = false;
    };
    std::map<std::pair<int, int>, Side> sides;
    const auto sideOf = [&sides](int a, int b) -> Side& { return sides[std::minmax(a, b)]; };
    for (const auto& [a, b] : outline) {
        Side& side = sideOf(a, b);
        side.rim = true;
        side.from = a;
        side.to = b;
    }
    eachSide([&](int a, int b) {
        if (joined[static_cast<size_t>(a)][0].first != 0 && joined[static_cast<size_t>(b)][0].first != 0) {
            Side& side = sideOf(a, b);
            ++side.triangles;
            if (!side.rim) {
                side.from = b; // as the triangle that is missing beside it has it
                side.to = a;
            }
        }
    });
    std::vector<Side> gaps;
    bool any = false;
    for (const auto& [ends, side] : sides) {
        if (side.rim ? side.triangles == 0 : side.triangles == 1) {
            gaps.push_back(side);
            any = any || side.rim;
        }
    }
    open = !gaps.empty();
    std::vector<std::array<int, 3>> made;
    if (!any) {
        return made;
    }
    std::vector<char> used(gaps.size(), 0);
    for (size_t first = 0; first < gaps.size(); ++first) {
        if (used[first] || gaps[first].rim) {
            continue; // from a triangle's side, which says the way round
        }
        std::vector<size_t> taken{first};
        std::vector<int> round{gaps[first].from, gaps[first].to};
        while (round.back() != round.front()) {
            const auto next = std::ranges::find_if(gaps, [&](const Side& s) {
                const size_t i = static_cast<size_t>(&s - gaps.data());
                return !used[i] && std::ranges::find(taken, i) == taken.end() && (s.from == round.back() || (s.rim && s.to == round.back()));
            });
            if (next == gaps.end()) {
                break;
            }
            taken.push_back(static_cast<size_t>(next - gaps.begin()));
            round.push_back(next->from == round.back() ? next->to : next->from);
        }
        const gp_Pnt start = mesh->Node(round.front());
        if (round.back() != round.front() || round.size() < 4 ||
            std::ranges::any_of(round, [&](int node) { return mesh->Node(node).Distance(start) > size; })) {
            continue;
        }
        for (const size_t i : taken) {
            used[i] = 1;
        }
        for (size_t i = 1; i + 2 < round.size(); ++i) {
            made.push_back({round[0], round[i], round[i + 1]});
        }
    }
    return made;
}

// The mesh of one face while it is worked on. Triangles go round as the surface's parameters do.
class Patch {
public:
    explicit Patch(const TopoDS_Face& face) : m_face(TopoDS::Face(face.Oriented(TopAbs_FORWARD))), m_surface(m_face, false) {}

    // The mesh the face has. False if it is none that can be worked on.
    bool read(const Handle(Poly_Triangulation)& mesh, const TopLoc_Location& place) {
        if (!mesh->HasUVNodes()) {
            return false;
        }
        m_nodes.reserve(static_cast<size_t>(mesh->NbNodes()));
        for (int i = 1; i <= mesh->NbNodes(); ++i) {
            m_nodes.push_back({mesh->UVNode(i), mesh->Node(i).Transformed(place.Transformation())});
        }
        m_triangles.reserve(static_cast<size_t>(mesh->NbTriangles()));
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            int a = 0, b = 0, c = 0;
            mesh->Triangle(i).Get(a, b, c);
            m_triangles.push_back({{a - 1, b - 1, c - 1}, {-1, -1, -1}});
        }
        return true;
    }

    // Whether the mesh is farther from the surface than `most` somewhere between its nodes.
    bool strays(double most) const {
        for (int t = 0; t < static_cast<int>(m_triangles.size()); ++t) {
            const Triangle& at = m_triangles[static_cast<size_t>(t)];
            for (int k = 0; k < 3; ++k) {
                if (at.node[size_t(k)] < at.node[size_t((k + 1) % 3)] && heightOver(t, middle(t, k)) > most) {
                    return true;
                }
            }
        }
        return false;
    }

    // Triangles from the outline alone. False if that is not whole.
    bool fill(double deflection, double angle) {
        std::vector<std::vector<int>> loops;
        for (TopoDS_Iterator it(m_face); it.More(); it.Next()) {
            if (it.Value().ShapeType() != TopAbs_WIRE) {
                continue;
            }
            std::vector<int> loop;
            if (!addLoop(TopoDS::Wire(it.Value()), deflection, angle, loop)) {
                return false;
            }
            if (loop.size() >= 3) {
                loops.push_back(std::move(loop));
            }
        }
        if (loops.empty()) {
            return false;
        }
        measure();
        clip(joined(std::move(loops)));
        return !m_triangles.empty();
    }

    // Puts in nodes on the surface until the mesh follows it.
    void refine(double deflection, std::optional<double> angle) {
        if (!link()) {
            return;
        }
        measure();
        flip(deflection);
        constexpr int kMostPasses = 24;
        constexpr size_t kMostNodes = 400000;
        for (int pass = 0; pass < kMostPasses && m_nodes.size() < kMostNodes; ++pass) {
            bool any = false;
            for (int t = 0, n = static_cast<int>(m_triangles.size()); t < n; ++t) {
                for (int k = 0; k < 3; ++k) {
                    if (m_triangles[size_t(t)].beside[size_t(k)] >= 0 && tooFlat(t, k, deflection, angle) && split(t, k)) {
                        any = true;
                        break;
                    }
                }
            }
            for (int t = 0, n = static_cast<int>(m_triangles.size()); t < n; ++t) {
                if (const gp_Pnt2d at = centre(t); heightOver(t, at) > deflection) {
                    split(t, at);
                    any = true;
                }
            }
            if (!any) {
                break;
            }
            flip(deflection);
        }
    }

    // Into the triangulation it was read from: the nodes there stay as they are.
    void write(const Handle(Poly_Triangulation)& mesh, const TopLoc_Location& place) const {
        const int had = mesh->NbNodes(), nodes = static_cast<int>(m_nodes.size());
        if (mesh->HasNormals()) {
            mesh->RemoveNormals();
        }
        mesh->ResizeNodes(nodes, true);
        put(mesh, place, had);
        mesh->ResizeTriangles(static_cast<int>(m_triangles.size()), false);
        putTriangles(mesh);
    }

    // As the face's only triangulation, with its edges' places in it.
    void replace(double deflection) const {
        const Handle(Poly_Triangulation) mesh =
            new Poly_Triangulation(static_cast<int>(m_nodes.size()), static_cast<int>(m_triangles.size()), true);
        mesh->Deflection(deflection);
        const TopLoc_Location& place = m_face.Location();
        put(mesh, place, 0);
        putTriangles(mesh);
        BRep_Builder builder;
        TopLoc_Location before;
        if (const Handle(Poly_Triangulation) old = BRep_Tool::Triangulation(m_face, before); !old.IsNull()) {
            for (const auto& [edge, sides] : m_lines) {
                builder.UpdateEdge(TopoDS::Edge(edge), Handle(Poly_PolygonOnTriangulation)(), old, place);
            }
        }
        builder.UpdateFace(m_face, mesh);
        for (const auto& [edge, sides] : m_lines) {
            const TopoDS_Edge& e = TopoDS::Edge(edge);
            if (!sides[0].IsNull() && !sides[1].IsNull()) {
                builder.UpdateEdge(e, sides[0], sides[1], mesh, place);
            } else {
                builder.UpdateEdge(e, sides[0].IsNull() ? sides[1] : sides[0], mesh, place);
            }
        }
    }

private:
    struct Node {
        gp_Pnt2d uv;
        gp_Pnt at;
    };
    struct Triangle {
        std::array<int, 3> node;
        std::array<int, 3> beside; // across the side from node k to the next; -1: the outline
    };
    struct Sample {
        double at;
        gp_Pnt point;
    };

    // The points along an edge, as a face beside it has them.
    static std::vector<Sample> samplesOf(const TopoDS_Edge& edge, double deflection, double angle) {
        std::vector<Sample> out;
        for (int i = 1;; ++i) {
            Handle(Poly_PolygonOnTriangulation) line;
            Handle(Poly_Triangulation) mesh;
            TopLoc_Location place;
            BRep_Tool::PolygonOnTriangulation(edge, line, mesh, place, i);
            if (line.IsNull() || mesh.IsNull()) {
                break;
            }
            if (!line->HasParameters() || line->NbNodes() < 2) {
                continue;
            }
            for (int k = 1; k <= line->NbNodes(); ++k) {
                out.push_back({line->Parameter(k), mesh->Node(line->Node(k)).Transformed(place.Transformation())});
            }
            return out;
        }
        const BRepAdaptor_Curve curve(edge);
        const GCPnts_TangentialDeflection points(curve, angle, deflection);
        for (int k = 1; k <= points.NbPoints(); ++k) {
            out.push_back({points.Parameter(k), points.Value(k)});
        }
        const TopoDS_Edge forward = TopoDS::Edge(edge.Oriented(TopAbs_FORWARD));
        if (const TopoDS_Vertex v = TopExp::FirstVertex(forward); !v.IsNull() && !out.empty()) {
            out.front().point = BRep_Tool::Pnt(v);
        }
        if (const TopoDS_Vertex v = TopExp::LastVertex(forward); !v.IsNull() && !out.empty()) {
            out.back().point = BRep_Tool::Pnt(v);
        }
        return out;
    }

    bool addLoop(const TopoDS_Wire& wire, double deflection, double angle, std::vector<int>& loop) {
        int edges = 0, seen = 0;
        for (TopoDS_Iterator it(wire); it.More(); it.Next()) {
            ++edges;
        }
        struct Along {
            TopoDS_Edge edge;
            std::vector<int> nodes; // in the curve's direction
            std::vector<double> at;
        };
        std::vector<Along> all;
        const auto meets = [this](int a, int b) {
            const Node &m = m_nodes[size_t(a)], &n = m_nodes[size_t(b)];
            gp_Pnt p;
            gp_Vec du, dv;
            m_surface.D1(m.uv.X(), m.uv.Y(), p, du, dv);
            const gp_Vec2d apart(m.uv, n.uv);
            constexpr double kSame = 1e-4; // mm along the surface: the curves of two edges end at one vertex, or on two sides of a seam
            return m.at.Distance(n.at) < 1e-7 && (du * apart.X()).Magnitude() + (dv * apart.Y()).Magnitude() < std::max(kSame, 1e-3 * size());
        };
        for (BRepTools_WireExplorer it(wire, m_face); it.More(); it.Next()) {
            ++seen;
            const TopoDS_Edge& edge = it.Current();
            double first = 0.0, last = 0.0;
            const Handle(Geom2d_Curve) flat = BRep_Tool::CurveOnSurface(edge, m_face, first, last);
            if (flat.IsNull()) {
                return false;
            }
            std::vector<Sample> samples;
            const bool pole = BRep_Tool::Degenerated(edge);
            if (pole) {
                const gp_Pnt at = BRep_Tool::Pnt(it.CurrentVertex());
                samples = {{first, at}, {last, at}};
            } else {
                samples = samplesOf(edge, deflection, angle);
            }
            if (samples.size() < 2) {
                return false;
            }
            const bool back = edge.Orientation() == TopAbs_REVERSED;
            if (back) {
                std::ranges::reverse(samples);
            }
            Along along{edge, {}, {}};
            for (const Sample& s : samples) {
                m_nodes.push_back({flat->Value(s.at), s.point});
                int index = static_cast<int>(m_nodes.size()) - 1;
                if (along.nodes.empty() && !loop.empty() && meets(loop.back(), index)) {
                    m_nodes.pop_back();
                    index = loop.back();
                } else {
                    loop.push_back(index);
                }
                along.nodes.push_back(index);
                along.at.push_back(s.at);
            }
            if (!pole) {
                all.push_back(std::move(along));
            }
        }
        if (seen != edges) {
            return false; // it does not hang together
        }
        if (loop.size() > 1 && meets(loop.back(), loop.front())) {
            const int gone = loop.back(), first = loop.front();
            loop.pop_back();
            for (Along& a : all) {
                std::ranges::replace(a.nodes, gone, first);
            }
        }
        for (Along& a : all) {
            const bool back = a.edge.Orientation() == TopAbs_REVERSED;
            if (back) {
                std::ranges::reverse(a.nodes);
                std::ranges::reverse(a.at);
            }
            const int n = static_cast<int>(a.nodes.size());
            const Handle(Poly_PolygonOnTriangulation) line = new Poly_PolygonOnTriangulation(n, true);
            for (int i = 0; i < n; ++i) {
                line->SetNode(i + 1, a.nodes[size_t(i)] + 1);
                line->SetParameter(i + 1, a.at[size_t(i)]);
            }
            m_lines[a.edge.Oriented(TopAbs_FORWARD)][back ? 1 : 0] = line;
        }
        return true;
    }

    // How large the face is, about.
    double size() const {
        double most = 0.0;
        for (const Node& n : m_nodes) {
            most = std::max(most, n.at.Distance(m_nodes.front().at));
        }
        return std::min(most, 1.0);
    }

    // How many mm a step of the parameters is, on the whole.
    void measure() {
        double u = 0.0, v = 0.0;
        const size_t step = std::max<size_t>(1, m_nodes.size() / 64);
        int n = 0;
        for (size_t i = 0; i < m_nodes.size(); i += step, ++n) {
            gp_Pnt p;
            gp_Vec du, dv;
            m_surface.D1(m_nodes[i].uv.X(), m_nodes[i].uv.Y(), p, du, dv);
            u += du.Magnitude();
            v += dv.Magnitude();
        }
        m_perU = u > 0.0 ? u / n : 1.0;
        m_perV = v > 0.0 ? v / n : 1.0;
    }

    gp_Pnt2d flat(int node) const {
        const gp_Pnt2d& uv = m_nodes[size_t(node)].uv;
        return {uv.X() * m_perU, uv.Y() * m_perV};
    }
    // Twice the area of a triangle of the parameters: more than 0 when it goes round as they do.
    static double turn(const gp_Pnt2d& a, const gp_Pnt2d& b, const gp_Pnt2d& c) {
        return (b.X() - a.X()) * (c.Y() - a.Y()) - (b.Y() - a.Y()) * (c.X() - a.X());
    }
    static bool cross(const gp_Pnt2d& a, const gp_Pnt2d& b, const gp_Pnt2d& c, const gp_Pnt2d& d) {
        return turn(a, b, c) * turn(a, b, d) < 0.0 && turn(c, d, a) * turn(c, d, b) < 0.0;
    }

    // The outline and its holes as one loop, with a bridge there and back to each hole.
    std::vector<int> joined(std::vector<std::vector<int>> loops) const {
        const auto area = [this](const std::vector<int>& loop) {
            double sum = 0.0;
            for (size_t i = 0; i < loop.size(); ++i) {
                const gp_Pnt2d a = flat(loop[i]), b = flat(loop[(i + 1) % loop.size()]);
                sum += a.X() * b.Y() - b.X() * a.Y();
            }
            return sum;
        };
        const auto outer = std::ranges::max_element(loops, {}, [&](const auto& loop) { return std::abs(area(loop)); });
        std::vector<int> all = std::move(*outer);
        loops.erase(outer);
        while (!loops.empty()) {
            struct Bridge {
                double length;
                size_t loop, from, to;
            };
            std::vector<Bridge> bridges;
            for (size_t l = 0; l < loops.size(); ++l) {
                for (size_t j = 0; j < loops[l].size(); ++j) {
                    Bridge best{std::numeric_limits<double>::max(), l, 0, j};
                    for (size_t i = 0; i < all.size(); ++i) {
                        if (const double d = flat(all[i]).SquareDistance(flat(loops[l][j])); d < best.length) {
                            best.length = d;
                            best.from = i;
                        }
                    }
                    bridges.push_back(best);
                }
            }
            std::ranges::sort(bridges, {}, &Bridge::length);
            const auto free = [&](const Bridge& b) {
                const gp_Pnt2d from = flat(all[b.from]), to = flat(loops[b.loop][b.to]);
                const auto clear = [&](const std::vector<int>& loop) {
                    for (size_t i = 0; i < loop.size(); ++i) {
                        if (cross(from, to, flat(loop[i]), flat(loop[(i + 1) % loop.size()]))) {
                            return false;
                        }
                    }
                    return true;
                };
                return clear(all) && std::ranges::all_of(loops, clear);
            };
            const auto found = std::ranges::find_if(bridges, free);
            const Bridge b = found == bridges.end() ? bridges.front() : *found;
            std::vector<int> hole = std::move(loops[b.loop]);
            loops.erase(loops.begin() + static_cast<std::ptrdiff_t>(b.loop));
            std::ranges::rotate(hole, hole.begin() + static_cast<std::ptrdiff_t>(b.to));
            hole.push_back(hole.front());
            hole.push_back(all[b.from]);
            all.insert(all.begin() + static_cast<std::ptrdiff_t>(b.from) + 1, hole.begin(), hole.end());
        }
        if (area(all) < 0.0) {
            std::ranges::reverse(all);
        }
        return all;
    }

    // Cuts one corner after the other off the loop, the best shaped triangle first. However the outline runs, every piece
    // of it gets one triangle and every side inside two.
    void clip(const std::vector<int>& loop) {
        enum class State { Unknown, Fits, Blocked, Hollow };
        struct Corner {
            int node, before, after;
            State state = State::Unknown;
            double round = 0.0; // the radius of the circle through its triangle
            int blocker = -1;
            bool gone = false;
        };
        const int n = static_cast<int>(loop.size());
        std::vector<Corner> corners;
        corners.reserve(loop.size());
        for (int i = 0; i < n; ++i) {
            corners.push_back({loop[size_t(i)], (i + n - 1) % n, (i + 1) % n});
        }
        const auto look = [&](int i) {
            Corner& c = corners[size_t(i)];
            const int a = corners[size_t(c.before)].node, b = c.node, d = corners[size_t(c.after)].node;
            const gp_Pnt2d fa = flat(a), fb = flat(b), fd = flat(d);
            c.blocker = -1;
            c.state = turn(fa, fb, fd) > 1e-9 * fa.Distance(fb) * fb.Distance(fd) ? State::Unknown : State::Hollow;
            const gp_Pnt &pa = m_nodes[size_t(a)].at, &pb = m_nodes[size_t(b)].at, &pd = m_nodes[size_t(d)].at;
            const double ab = pa.Distance(pb), bd = pb.Distance(pd), da = pd.Distance(pa);
            const double area = gp_Vec(pa, pb).Crossed(gp_Vec(pa, pd)).Magnitude();
            c.round = std::min({ab, bd, da}) < 1e-9 ? 0.0 : area > 0.0 ? ab * bd * da / (2.0 * area) : std::numeric_limits<double>::max();
        };
        const auto test = [&](int i) { // whether another corner of the loop is in its triangle
            Corner& c = corners[size_t(i)];
            const int a = corners[size_t(c.before)].node, b = c.node, d = corners[size_t(c.after)].node;
            const gp_Pnt2d fa = flat(a), fb = flat(b), fd = flat(d);
            c.state = State::Fits;
            for (int k = corners[size_t(c.after)].after; k != c.before; k = corners[size_t(k)].after) {
                const int node = corners[size_t(k)].node;
                if (node == a || node == b || node == d) {
                    continue;
                }
                const gp_Pnt2d p = flat(node);
                if (turn(fa, fb, p) >= 0.0 && turn(fb, fd, p) >= 0.0 && turn(fd, fa, p) >= 0.0) {
                    c.state = State::Blocked;
                    c.blocker = k;
                    return;
                }
            }
        };
        for (int i = 0; i < n; ++i) {
            look(i);
        }
        int first = 0;
        for (int left = n; left >= 3; --left) {
            int best = -1;
            for (;;) {
                best = -1;
                int i = first;
                do {
                    const Corner& c = corners[size_t(i)];
                    if ((c.state == State::Unknown || c.state == State::Fits) && (best < 0 || c.round < corners[size_t(best)].round)) {
                        best = i;
                    }
                    i = c.after;
                } while (i != first);
                if (best < 0 || corners[size_t(best)].state == State::Fits) {
                    break;
                }
                test(best);
                if (corners[size_t(best)].state == State::Fits) {
                    break;
                }
            }
            if (best < 0) { // the outline touches or crosses itself: the best there is
                for (const State wanted : {State::Blocked, State::Hollow}) {
                    int i = first;
                    do {
                        const Corner& c = corners[size_t(i)];
                        if (c.state == wanted && (best < 0 || c.round < corners[size_t(best)].round)) {
                            best = i;
                        }
                        i = c.after;
                    } while (i != first);
                    if (best >= 0) {
                        break;
                    }
                }
            }
            Corner& c = corners[size_t(best)];
            m_triangles.push_back({{corners[size_t(c.before)].node, c.node, corners[size_t(c.after)].node}, {-1, -1, -1}});
            c.gone = true;
            corners[size_t(c.before)].after = c.after;
            corners[size_t(c.after)].before = c.before;
            first = c.after;
            look(c.before);
            look(c.after);
            for (Corner& other : corners) {
                if (!other.gone && other.state == State::Blocked && other.blocker == best) {
                    other.state = State::Unknown;
                }
            }
        }
    }

    // Finds what lies beside each triangle. False where more than two share a side.
    bool link() {
        std::vector<std::array<int, 4>> sides; // the nodes in order, the triangle, which of its sides
        sides.reserve(3 * m_triangles.size());
        for (int t = 0; t < static_cast<int>(m_triangles.size()); ++t) {
            for (int k = 0; k < 3; ++k) {
                const int a = m_triangles[size_t(t)].node[size_t(k)], b = m_triangles[size_t(t)].node[size_t((k + 1) % 3)];
                sides.push_back({std::min(a, b), std::max(a, b), t, k});
            }
        }
        std::ranges::sort(sides);
        for (size_t i = 0; i < sides.size();) {
            size_t end = i + 1;
            while (end < sides.size() && sides[end][0] == sides[i][0] && sides[end][1] == sides[i][1]) {
                ++end;
            }
            if (end - i > 2) {
                return false;
            }
            if (end - i == 2) {
                m_triangles[size_t(sides[i][2])].beside[size_t(sides[i][3])] = sides[i + 1][2];
                m_triangles[size_t(sides[i + 1][2])].beside[size_t(sides[i + 1][3])] = sides[i][2];
            }
            i = end;
        }
        return true;
    }

    gp_Pnt2d middle(int t, int k) const {
        const Triangle& at = m_triangles[size_t(t)];
        const gp_Pnt2d &a = m_nodes[size_t(at.node[size_t(k)])].uv, &b = m_nodes[size_t(at.node[size_t((k + 1) % 3)])].uv;
        return {0.5 * (a.X() + b.X()), 0.5 * (a.Y() + b.Y())};
    }
    gp_Pnt2d centre(int t) const {
        gp_XY sum(0.0, 0.0);
        for (const int node : m_triangles[size_t(t)].node) {
            sum += m_nodes[size_t(node)].uv.XY();
        }
        return gp_Pnt2d(sum / 3.0);
    }
    // How far the surface at `uv` is from the plane of a triangle; 0 for one that is only a line.
    double heightOver(int t, const gp_Pnt2d& uv) const {
        const Triangle& at = m_triangles[size_t(t)];
        const gp_Pnt &a = m_nodes[size_t(at.node[0])].at, &b = m_nodes[size_t(at.node[1])].at, &c = m_nodes[size_t(at.node[2])].at;
        const gp_Vec ab(a, b), ac(a, c), normal = ab.Crossed(ac);
        const double area = normal.Magnitude(), longest = std::max({ab.Magnitude(), ac.Magnitude(), b.Distance(c)});
        if (area < 1e-6 * longest * longest) {
            return 0.0;
        }
        return std::abs(gp_Vec(a, m_surface.Value(uv.X(), uv.Y())).Dot(normal)) / area;
    }
    bool tooFlat(int t, int k, double deflection, std::optional<double> angle) const {
        const Triangle& at = m_triangles[size_t(t)];
        const gp_Pnt &a = m_nodes[size_t(at.node[size_t(k)])].at, &b = m_nodes[size_t(at.node[size_t((k + 1) % 3)])].at;
        const double length = a.Distance(b);
        if (length < 2.0 * deflection) {
            return false;
        }
        const gp_Pnt2d uv = middle(t, k);
        const double off = std::max(heightOver(t, uv), heightOver(at.beside[size_t(k)], uv));
        return off > deflection || (angle && off > 0.125 * *angle * length && length > 6.0 * deflection);
    }

    // Which side of a triangle runs from `a` to `b`; 3: none.
    int sideOf(int t, int a, int b) const {
        const auto& node = m_triangles[size_t(t)].node;
        int k = 0;
        while (k < 3 && (node[size_t(k)] != a || node[size_t((k + 1) % 3)] != b)) {
            ++k;
        }
        return k;
    }
    // Tells the triangle beyond the side from `a` to `b` what is there now.
    void relink(int beyond, int a, int b, int now) {
        if (beyond >= 0) {
            if (const int k = sideOf(beyond, b, a); k < 3) {
                m_triangles[size_t(beyond)].beside[size_t(k)] = now;
            }
        }
    }
    int add(const gp_Pnt2d& uv) {
        m_nodes.push_back({uv, m_surface.Value(uv.X(), uv.Y())});
        return static_cast<int>(m_nodes.size()) - 1;
    }

    // A node in the middle of a side: both triangles there become two.
    bool split(int t, int k) {
        const Triangle& one = m_triangles[size_t(t)];
        const int u = one.beside[size_t(k)], l = sideOf(u, one.node[size_t((k + 1) % 3)], one.node[size_t(k)]);
        if (l > 2) {
            return false; // it is folded over there
        }
        const int node = add(middle(t, k));
        const auto halve = [&](int which, int side) { // the half at the side's start stays
            Triangle& old = m_triangles[size_t(which)];
            const int b = old.node[size_t((side + 1) % 3)], c = old.node[size_t((side + 2) % 3)], past = old.beside[size_t((side + 1) % 3)];
            const int fresh = static_cast<int>(m_triangles.size());
            old.node[size_t((side + 1) % 3)] = node;
            old.beside[size_t((side + 1) % 3)] = fresh;
            relink(past, b, c, fresh);
            m_triangles.push_back({{node, b, c}, {-1, past, which}});
            return fresh;
        };
        const int half = halve(t, k), other = halve(u, l);
        // Along the side the triangles run against one another: the start of one is beside the end of the other.
        m_triangles[size_t(t)].beside[size_t(k)] = other;
        m_triangles[size_t(other)].beside[0] = t;
        m_triangles[size_t(u)].beside[size_t(l)] = half;
        m_triangles[size_t(half)].beside[0] = u;
        return true;
    }
    // A node inside a triangle, which becomes three.
    void split(int t, const gp_Pnt2d& uv) {
        const int node = add(uv);
        const Triangle old = m_triangles[size_t(t)];
        const int second = static_cast<int>(m_triangles.size()), third = second + 1;
        m_triangles[size_t(t)] = {{old.node[0], old.node[1], node}, {old.beside[0], second, third}};
        m_triangles.push_back({{old.node[1], old.node[2], node}, {old.beside[1], third, t}});
        m_triangles.push_back({{old.node[2], old.node[0], node}, {old.beside[2], t, second}});
        relink(old.beside[1], old.node[1], old.node[2], second);
        relink(old.beside[2], old.node[2], old.node[0], third);
    }

    // Swaps the diagonal of two triangles where that makes better ones.
    void flip(double deflection) {
        constexpr int kMostRounds = 12;
        for (int round = 0; round < kMostRounds; ++round) {
            bool any = false;
            for (int t = 0; t < static_cast<int>(m_triangles.size()); ++t) {
                for (int k = 0; k < 3; ++k) {
                    const int u = m_triangles[size_t(t)].beside[size_t(k)];
                    if (u <= t) {
                        continue;
                    }
                    const Triangle one = m_triangles[size_t(t)], two = m_triangles[size_t(u)];
                    const int a = one.node[size_t(k)], b = one.node[size_t((k + 1) % 3)], c = one.node[size_t((k + 2) % 3)];
                    const int l = sideOf(u, b, a), d = l > 2 ? c : two.node[size_t((l + 2) % 3)];
                    if (c == d) {
                        continue;
                    }
                    const gp_Pnt &pa = m_nodes[size_t(a)].at, &pb = m_nodes[size_t(b)].at, &pc = m_nodes[size_t(c)].at, &pd = m_nodes[size_t(d)].at;
                    const auto cosine = [](const gp_Pnt& at, const gp_Pnt& p, const gp_Pnt& q) {
                        const gp_Vec m(at, p), n(at, q);
                        const double both = m.Magnitude() * n.Magnitude();
                        return both > 0.0 ? std::clamp(m.Dot(n) / both, -1.0, 1.0) : 1.0;
                    };
                    constexpr double kBetter = 1e-3; // radians
                    if (std::acos(cosine(pc, pa, pb)) + std::acos(cosine(pd, pa, pb)) < std::acos(-1.0) + kBetter) {
                        continue;
                    }
                    const gp_Pnt2d fa = flat(a), fb = flat(b), fc = flat(c), fd = flat(d);
                    const double least = 1e-9 * fc.SquareDistance(fd);
                    if (turn(fa, fd, fc) <= least || turn(fd, fb, fc) <= least) {
                        continue;
                    }
                    // The new side may be there already, from a triangle beside both: they would share two sides then.
                    if (std::ranges::any_of(two.beside, [&](int x) {
                            return x >= 0 && x != t && (sideOf(x, c, d) < 3 || sideOf(x, d, c) < 3);
                        })) {
                        continue;
                    }
                    const gp_Pnt2d &uc = m_nodes[size_t(c)].uv, &ud = m_nodes[size_t(d)].uv;
                    const gp_Pnt on = m_surface.Value(0.5 * (uc.X() + ud.X()), 0.5 * (uc.Y() + ud.Y()));
                    const auto fromLine = [&on](const gp_Pnt& p, const gp_Pnt& q) {
                        const double length = p.Distance(q);
                        return length > 0.0 ? gp_Vec(p, on).Crossed(gp_Vec(p, q)).Magnitude() / length : p.Distance(on);
                    };
                    const gp_Pnt2d &ua = m_nodes[size_t(a)].uv, &ub = m_nodes[size_t(b)].uv;
                    const gp_Pnt now = m_surface.Value(0.5 * (ua.X() + ub.X()), 0.5 * (ua.Y() + ub.Y()));
                    const double had = gp_Vec(pa, now).Crossed(gp_Vec(pa, pb)).Magnitude() / std::max(pa.Distance(pb), 1e-12);
                    if (fromLine(pc, pd) > std::max(deflection, had)) {
                        continue; // across a bend
                    }
                    const int bc = one.beside[size_t((k + 1) % 3)], ca = one.beside[size_t((k + 2) % 3)];
                    const int ad = two.beside[size_t((l + 1) % 3)], db = two.beside[size_t((l + 2) % 3)];
                    m_triangles[size_t(t)] = {{a, d, c}, {ad, u, ca}};
                    m_triangles[size_t(u)] = {{d, b, c}, {db, bc, t}};
                    relink(ad, a, d, t);
                    relink(bc, b, c, u);
                    any = true;
                    break;
                }
            }
            if (!any) {
                break;
            }
        }
    }

    void put(const Handle(Poly_Triangulation)& mesh, const TopLoc_Location& place, int from) const {
        const gp_Trsf back = place.Transformation().Inverted();
        for (int i = from; i < static_cast<int>(m_nodes.size()); ++i) {
            mesh->SetNode(i + 1, m_nodes[size_t(i)].at.Transformed(back));
            mesh->SetUVNode(i + 1, m_nodes[size_t(i)].uv);
        }
    }
    void putTriangles(const Handle(Poly_Triangulation)& mesh) const {
        for (int i = 0; i < static_cast<int>(m_triangles.size()); ++i) {
            const auto& n = m_triangles[size_t(i)].node;
            mesh->SetTriangle(i + 1, Poly_Triangle(n[0] + 1, n[1] + 1, n[2] + 1));
        }
    }

    TopoDS_Face m_face;
    BRepAdaptor_Surface m_surface;
    std::vector<Node> m_nodes;
    std::vector<Triangle> m_triangles;
    std::map<TopoDS_Shape, std::array<Handle(Poly_PolygonOnTriangulation), 2>, bool (*)(const TopoDS_Shape&, const TopoDS_Shape&)> m_lines{
        [](const TopoDS_Shape& a, const TopoDS_Shape& b) { return a.TShape().get() < b.TShape().get(); }};
    double m_perU = 1.0, m_perV = 1.0;
};

// The faces of a shape, each once however often it is there.
std::vector<TopoDS_Face> facesOf(const TopoDS_Shape& shape) {
    std::vector<TopoDS_Face> out;
    std::set<const TopoDS_TShape*> seen;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        if (seen.insert(it.Current().TShape().get()).second) {
            out.push_back(TopoDS::Face(it.Current()));
        }
    }
    return out;
}

bool refill(const TopoDS_Face& face, double deflection, double angle) {
    if (BRep_Tool::Surface(face).IsNull()) {
        return false;
    }
    try {
        Patch patch(face);
        if (!patch.fill(deflection, angle)) {
            return false;
        }
        patch.refine(deflection, angle);
        patch.replace(deflection);
        return true;
    } catch (const Standard_Failure&) {
        return false;
    }
}

} // namespace

int fillUnmeshed(const TopoDS_Shape& shape, double deflection, double angle) {
    int left = 0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        TopLoc_Location place;
        if (BRep_Tool::Triangulation(face, place).IsNull() && !refill(face, deflection, angle)) {
            ++left;
        }
    }
    return left;
}

int mendMesh(const TopoDS_Shape& shape, double deflection, double angle) {
    int left = fillUnmeshed(shape, deflection, angle);
    const std::vector<TopoDS_Face> faces = facesOf(shape);
    const double narrow = 5.0 * deflection;
    std::vector<char> curved(faces.size(), 0);
    for (size_t i = 0; i < faces.size(); ++i) {
        TopLoc_Location place;
        Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(faces[i], place);
        if (mesh.IsNull()) {
            continue;
        }
        bool open = false;
        if (const auto more = missingTriangles(faces[i], mesh, place, narrow, open); !more.empty()) {
            const int had = mesh->NbTriangles();
            mesh->ResizeTriangles(had + static_cast<int>(more.size()), true);
            for (size_t k = 0; k < more.size(); ++k) {
                mesh->SetTriangle(had + 1 + static_cast<int>(k), Poly_Triangle(more[k][0], more[k][1], more[k][2]));
            }
            missingTriangles(faces[i], mesh, place, narrow, open);
        }
        if (open && !refill(faces[i], deflection, angle)) {
            ++left;
        }
        curved[i] = !open && BRepAdaptor_Surface(faces[i], false).GetType() != GeomAbs_Plane;
    }
    // The mesher itself stays within the deflection, give or take a little.
    constexpr double kStrays = 3.0;
    OSD_Parallel::For(0, static_cast<int>(faces.size()), [&](int i) {
        TopLoc_Location place;
        const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(faces[size_t(i)], place);
        if (mesh.IsNull()) {
            return;
        }
        if (curved[size_t(i)]) {
            try {
                Patch patch(faces[size_t(i)]);
                if (patch.read(mesh, place) && patch.strays(kStrays * deflection)) {
                    patch.refine(deflection, std::nullopt);
                    patch.write(mesh, place);
                }
            } catch (const Standard_Failure&) { // it stays as it was
            }
        }
        // Where two edges lie on each other their points can be 1e-17 apart, and who reads the file sees a gap.
        constexpr double kGrid = 1 << 30; // steps in a mm
        for (int n = 1; n <= mesh->NbNodes(); ++n) {
            const gp_Pnt p = mesh->Node(n);
            const auto snap = [](double x) { return std::round(x * kGrid) / kGrid + 0.0; };
            mesh->SetNode(n, {snap(p.X()), snap(p.Y()), snap(p.Z())});
        }
    });
    return left;
}

} // namespace bl::kernel
