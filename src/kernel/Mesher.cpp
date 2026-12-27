#include "kernel/Mesher.h"

#include "kernel/MeshMender.h"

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

#include <utility>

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
        fillUnmeshed(Shape(), Parameters().Deflection, Parameters().Angle);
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

} // namespace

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
