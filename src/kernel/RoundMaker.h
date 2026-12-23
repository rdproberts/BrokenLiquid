#pragma once

// The library's maker of rounds, with what it lacks: it can be stopped, and it gives up. A round that turns out
// not to settle (the outlines of some letters) is cut into thousands of ever shorter pieces there, for minutes.

#include <BRepBuilderAPI_MakeShape.hxx>
#include <ChFi3d_FilBuilder.hxx>
#include <ChFiDS_Spine.hxx>
#include <NCollection_Map.hxx>
#include <TopTools_ShapeMapHasher.hxx>

namespace bl::kernel {

class RoundBuilder : public ChFi3d_FilBuilder {
public:
    using ChFi3d_FilBuilder::ChFi3d_FilBuilder;

    void watch(const Message_ProgressRange* range) { m_range = range; }

protected:
    using ChFi3d_FilBuilder::PerformSurf;
    bool PerformSurf(NCollection_Sequence<occ::handle<ChFiDS_SurfData>>& pieces, const occ::handle<ChFiDS_ElSpine>& guide,
                     const occ::handle<ChFiDS_Spine>& spine, int side, const occ::handle<BRepAdaptor_Surface>& s1,
                     const occ::handle<Adaptor3d_TopolTool>& i1, const occ::handle<BRepAdaptor_Surface>& s2,
                     const occ::handle<Adaptor3d_TopolTool>& i2, double maxStep, double sag, double guideTolerance, double& first,
                     double& last, bool inside, bool approach, bool forward, bool onS1, bool onS2, const math_Vector& start, int& atFirst,
                     int& atLast) override;

private:
    // Throws when it was stopped or has taken more than `most` steps; `steps`: of the round being made.
    void step(int& steps, int most);

    const Message_ProgressRange* m_range = nullptr;
    bool m_over = false;
};

// As BRepFilletAPI_MakeFillet, of which it has what is used.
class RoundMaker : public BRepBuilderAPI_MakeShape {
public:
    explicit RoundMaker(const TopoDS_Shape& body) : m_builder(body) {}

    void Add(double radius, const TopoDS_Edge& edge) { Add(radius, radius, edge); }
    void Add(double first, double last, const TopoDS_Edge& edge);
    int NbContours() const { return m_builder.NbElements(); }
    int Contour(const TopoDS_Edge& edge) const { return m_builder.Contains(edge); }
    int NbEdges(int contour) const { return m_builder.Value(contour)->NbEdges(); }
    const TopoDS_Edge& Edge(int contour, int i) const { return m_builder.Value(contour)->Edges(i); }
    bool Closed(int contour) const { return m_builder.Closed(contour); }

    void Build(const Message_ProgressRange& range = Message_ProgressRange()) override;
    const NCollection_List<TopoDS_Shape>& Generated(const TopoDS_Shape& edge) override { return m_builder.Generated(edge); }
    const NCollection_List<TopoDS_Shape>& Modified(const TopoDS_Shape& face) override;
    bool IsDeleted(const TopoDS_Shape& face) override;

private:
    RoundBuilder m_builder;
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> m_faces; // of the result
};

} // namespace bl::kernel
