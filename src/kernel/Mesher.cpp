#include "kernel/Mesher.h"

#include <BRepMesh_Context.hxx>
#include <BRepMesh_DefaultRangeSplitter.hxx>
#include <BRepMesh_Delaun.hxx>
#include <BRepMesh_DelaunayBaseMeshAlgo.hxx>
#include <BRepMesh_DelaunayNodeInsertionMeshAlgo.hxx>
#include <BRepMesh_DiscretAlgoFactory.hxx>
#include <BRepMesh_DiscretFactory.hxx>
#include <BRepMesh_FaceDiscret.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepMesh_MeshAlgoFactory.hxx>
#include <BRep_Tool.hxx>
#include <Poly_PolygonOnTriangulation.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>

#include <algorithm>
#include <array>
#include <map>
#include <utility>
#include <vector>

namespace bl::kernel {
namespace {

// The mesher of a flat face. The library sorts the circles round its triangles into a grid whose cells
// get more with the points on the face; but it adds the points from one side to the other, which makes
// circles that reach over all the cells, and each of them is noted in every cell: gigabytes for the face
// round two thousand holes. With few cells that takes half the time and a fifth of the memory.
class FlatFace : public BRepMesh_DelaunayNodeInsertionMeshAlgo<BRepMesh_DefaultRangeSplitter, BRepMesh_DelaunayBaseMeshAlgo> {
protected:
    std::pair<int, int> getCellsCount(int points) override {
        constexpr int kMany = 2000;
        return points > kMany ? std::pair(2, 2)
                              : BRepMesh_DelaunayNodeInsertionMeshAlgo<BRepMesh_DefaultRangeSplitter,
                                                                       BRepMesh_DelaunayBaseMeshAlgo>::getCellsCount(points);
    }
};

class Algorithms : public BRepMesh_MeshAlgoFactory {
public:
    Handle(IMeshTools_MeshAlgo) GetAlgo(GeomAbs_SurfaceType type, const IMeshTools_Parameters& parameters) const override {
        if (type == GeomAbs_Plane && parameters.InternalVerticesMode && !parameters.EnableControlSurfaceDeflectionAllSurfaces) {
            return new FlatFace;
        }
        return BRepMesh_MeshAlgoFactory::GetAlgo(type, parameters);
    }
};

class Mesher : public BRepMesh_IncrementalMesh {
public:
    Mesher(const TopoDS_Shape& shape, double deflection, double angle, bool parallel) {
        SetShape(shape);
        ChangeParameters().Deflection = deflection;
        ChangeParameters().Angle = angle;
        ChangeParameters().InParallel = parallel;
    }
    using BRepMesh_IncrementalMesh::Perform;
    void Perform(const Message_ProgressRange& range) override {
        const Handle(BRepMesh_Context) context = new BRepMesh_Context;
        context->SetFaceDiscret(new BRepMesh_FaceDiscret(new Algorithms));
        Perform(context, range);
    }
};

constexpr const char* kName = "BrokenLiquid";

class MesherFactory : public BRepMesh_DiscretAlgoFactory {
public:
    MesherFactory() : BRepMesh_DiscretAlgoFactory(kName) {}
    Handle(BRepMesh_DiscretRoot) CreateAlgorithm(const TopoDS_Shape& shape, double deflection, double angle) override {
        return new Mesher(shape, deflection, angle, BRepMesh_IncrementalMesh::IsParallelDefault());
    }
};

// The triangles missing along the outline of a face: round each gap, the pieces of the outline that no triangle has
// and the sides of triangles that have none beside them.
std::vector<std::array<int, 3>> missingTriangles(const TopoDS_Face& face, const Handle(Poly_Triangulation)& mesh,
                                                 const TopLoc_Location& place, double size) {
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
    std::vector<Side> open;
    bool any = false;
    for (const auto& [ends, side] : sides) {
        if (side.rim ? side.triangles == 0 : side.triangles == 1) {
            open.push_back(side);
            any = any || side.rim;
        }
    }
    std::vector<std::array<int, 3>> made;
    if (!any) {
        return made;
    }
    std::vector<char> used(open.size(), 0);
    for (size_t first = 0; first < open.size(); ++first) {
        if (used[first] || open[first].rim) {
            continue; // from a triangle's side, which says the way round
        }
        std::vector<size_t> taken{first};
        std::vector<int> round{open[first].from, open[first].to};
        while (round.back() != round.front()) {
            const auto next = std::ranges::find_if(open, [&](const Side& s) {
                const size_t i = static_cast<size_t>(&s - open.data());
                return !used[i] && std::ranges::find(taken, i) == taken.end() && (s.from == round.back() || (s.rim && s.to == round.back()));
            });
            if (next == open.end()) {
                break;
            }
            taken.push_back(static_cast<size_t>(next - open.begin()));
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

} // namespace

void closeSlivers(const TopoDS_Shape& shape, double size) {
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        TopLoc_Location place;
        const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(face, place);
        if (mesh.IsNull() || mesh->NbTriangles() == 0) {
            continue;
        }
        const auto more = missingTriangles(face, mesh, place, size);
        if (more.empty()) {
            continue;
        }
        const int had = mesh->NbTriangles();
        mesh->ResizeTriangles(had + static_cast<int>(more.size()), true);
        for (size_t i = 0; i < more.size(); ++i) {
            mesh->SetTriangle(had + 1 + static_cast<int>(i), Poly_Triangle(more[i][0], more[i][1], more[i][2]));
        }
    }
}

void triangulate(const TopoDS_Shape& shape, double deflection, double angle, bool parallel) {
    Mesher(shape, deflection, angle, parallel).Perform(Message_ProgressRange());
}

void triangulateForDisplay() {
    if (BRepMesh_DiscretAlgoFactory::FindFactory(kName).IsNull()) {
        BRepMesh_DiscretAlgoFactory::RegisterFactory(new MesherFactory);
    }
    BRepMesh_DiscretFactory::Get().SetDefaultName(kName);
}

} // namespace bl::kernel
